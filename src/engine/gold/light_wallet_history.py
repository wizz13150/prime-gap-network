"""Incremental confirmed wallet activity with an exact chain cursor."""

from contextlib import closing
import sqlite3

from gold_chain_rules import SHORT_MATURITY_FROM, reward_confirmations
from light_work_client import WorkConnectionError
from report_commitment import decimal, hash_text


MAX_PAYMENT_INPUTS = 8


def confirmed_wallet_summary(path, client, script, payment=None, confirm_txid=None):
    head = client.status()
    if not head["ready"]:
        raise WorkConnectionError("Wallet history awaits the verified chain head")
    tip, height = head["head_hash"], head["head_height"]
    with closing(sqlite3.connect(path)) as db, db:
        db.execute("""CREATE TABLE IF NOT EXISTS wallet_cursor (
                   genesis TEXT NOT NULL, script TEXT NOT NULL, height INTEGER NOT NULL, block TEXT NOT NULL,
                   PRIMARY KEY(genesis,script))""")
        db.execute("""CREATE TABLE IF NOT EXISTS wallet_events (
                   genesis TEXT NOT NULL, script TEXT NOT NULL, kind TEXT NOT NULL, txid TEXT NOT NULL,
                   outpoint TEXT NOT NULL, vout INTEGER NOT NULL, amount INTEGER NOT NULL, height INTEGER NOT NULL,
                   block_time INTEGER NOT NULL, coinbase INTEGER NOT NULL,
                   PRIMARY KEY(genesis,script,kind,outpoint,vout))""")
        scope = client.genesis, script
        saved = db.execute("SELECT height,block FROM wallet_cursor WHERE genesis=? AND script=?", scope).fetchone()
        after, previous = saved if saved else (0, client.genesis)
        reply = client._exchange("POST", "/v1/wallet-activity", "PGN_LIGHT_WALLET_ACTIVITY_V1",
                                 dict(head_hash=tip, after=after, after_hash=previous, script=script))
        if not reply["ready"] or reply["head_hash"] != tip or reply["head_height"] != height:
            raise WorkConnectionError("The active chain moved while reading wallet activity")
        if reply.get("rebase") is True:
            db.execute("DELETE FROM wallet_events WHERE genesis=? AND script=?", scope)
            db.execute("DELETE FROM wallet_cursor WHERE genesis=? AND script=?", scope)
            return {"scanned_through": 0, "chain_height": height}
        end = reply.get("through")
        events = reply.get("events")
        block = hash_text(reply.get("through_hash"))
        if (reply.get("rebase") is not False or type(end) is not int or end != min(after + 24, height)
                or type(events) is not list or len(events) > 256
                or (end == height and block != tip) or (end == after and block != previous)):
            raise WorkConnectionError("The wallet history page is not bound to its cursor")
        for event in events:
            kind = event.get("type")
            txid, outpoint = hash_text(event.get("txid")), hash_text(event.get("outpoint"))
            index, event_height, timestamp = event.get("index"), event.get("height"), event.get("time")
            if (kind not in ("receive", "spend") or type(event.get("coinbase")) is not bool
                    or type(index) is not int or not 0 <= index < 1 << 32
                    or type(event_height) is not int or not after < event_height <= end
                    or type(timestamp) is not int or not 0 <= timestamp < 1 << 63
                    or (kind == "receive" and txid != outpoint) or (kind == "spend" and event["coinbase"])):
                raise WorkConnectionError("Invalid wallet event in a verified block range")
            event_block = hash_text(event.get("block"))
            if event_height == end and event_block != block:
                raise WorkConnectionError("The last wallet event is on another chain")
            amount = decimal(event.get("amount_atomic"), 10**18)
            db.execute("INSERT INTO wallet_events VALUES (?,?,?,?,?,?,?,?,?,?)",
                       (*scope, kind, txid, outpoint, index, amount, event_height, timestamp, event["coinbase"]))
        mismatch = db.execute("""SELECT 1 FROM wallet_events s LEFT JOIN wallet_events r
                   ON r.genesis=s.genesis AND r.script=s.script AND r.kind='receive'
                     AND r.outpoint=s.outpoint AND r.vout=s.vout AND r.amount=s.amount AND r.height<=s.height
                   WHERE s.genesis=? AND s.script=? AND s.kind='spend' AND r.txid IS NULL LIMIT 1""", scope).fetchone()
        if mismatch:
            raise WorkConnectionError("A wallet spend does not match a retained received output")
        db.execute("""INSERT INTO wallet_cursor VALUES (?,?,?,?) ON CONFLICT(genesis,script)
                   DO UPDATE SET height=excluded.height,block=excluded.block""", (*scope, end, block))
        result = {"scanned_through": end, "chain_height": height}
        if end != height:
            return result
        needed = reward_confirmations(client.genesis, head.get("median_time"))
        mature = height + 1 - needed
        available, immature = db.execute("""SELECT
            COALESCE(sum(CASE WHEN coinbase=0 OR r.height<=? THEN amount END),0),
            COALESCE(sum(CASE WHEN coinbase=1 AND r.height>? THEN amount END),0)
            FROM wallet_events r WHERE r.genesis=? AND r.script=? AND r.kind='receive'
            AND NOT EXISTS (SELECT 1 FROM wallet_events s WHERE s.genesis=r.genesis AND s.script=r.script
               AND s.kind='spend' AND s.outpoint=r.outpoint AND s.vout=r.vout)""",
            (mature, mature, *scope)).fetchone()
        recent = db.execute("""SELECT kind,txid,amount,height,block_time,coinbase FROM wallet_events
                              WHERE genesis=? AND script=? ORDER BY height DESC, txid LIMIT 10""", scope)
        result.update(available_atomic=str(available), immature_atomic=str(immature), reward_confirmations=needed,
                      reward_confirmations_since=SHORT_MATURITY_FROM[client.genesis] if needed < 101 else 0,
                      entries=[dict(kind=kind, txid=txid, amount_atomic=str(amount), time=stamp,
                                    confirmations=height-h+1, coinbase=bool(coinbase))
                               for kind, txid, amount, h, stamp, coinbase in recent])
        if confirm_txid is not None:
            # A spend stays in the verified history after its change and recipient output are spent.
            confirmed = db.execute("""SELECT 1 FROM wallet_events
                WHERE genesis=? AND script=? AND kind='spend' AND txid=? LIMIT 1""",
                                   (*scope, confirm_txid)).fetchone()
            result["confirmed_payment"] = confirmed is not None
        if payment is not None:
            amount, fee_for_inputs = payment
            available_coins = db.execute("""SELECT r.outpoint,r.vout,r.amount FROM wallet_events r
                    WHERE r.genesis=? AND r.script=? AND r.kind='receive'
                      AND (r.coinbase=0 OR r.height<=?)
                      AND NOT EXISTS(SELECT 1 FROM wallet_events s WHERE s.genesis=r.genesis
                        AND s.script=r.script AND s.kind='spend' AND s.outpoint=r.outpoint AND s.vout=r.vout)
                    ORDER BY r.amount DESC,r.height,r.outpoint,r.vout LIMIT ?""",
                                         (*scope, mature, MAX_PAYMENT_INPUTS))
            coins, total = [], 0
            for txid, index, value in available_coins:
                coins.append({"txid": txid, "index": index, "amount_atomic": str(value)})
                total += value
                if total >= amount + fee_for_inputs(len(coins)):
                    result.update(selected=coins, head_hash=tip)
                    break
        return result
