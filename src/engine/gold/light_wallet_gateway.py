"""Explicit wallet capability for the private pinned HTTPS gateway."""

from decimal import Decimal, InvalidOperation
import re

from light_gateway import CoreObservationError, HeadChanged, InvalidScope, LightGateway, _hash, _uint, _wire


ATOMIC = 10**10
MAX_ATOMIC = 10**18
RAW = re.compile(r"(?:[0-9a-f]{2}){1,1536}")
OWN_SCRIPT = re.compile(r"0014[0-9a-f]{40}")


def exact_atomic(value):
    if type(value) not in (str, int, Decimal):
        raise CoreObservationError("Core must supply exact monetary values")
    try:
        amount = Decimal(value)
    except InvalidOperation as error:
        raise CoreObservationError("Core returned an invalid amount") from error
    if not amount.is_finite() or not 0 <= amount <= MAX_ATOMIC // ATOMIC:
        raise CoreObservationError("Core returned an out-of-range amount")
    numerator, denominator = amount.as_integer_ratio()
    units, remainder = divmod(numerator * ATOMIC, denominator)
    if remainder:
        raise CoreObservationError("Core returned a non-atomic amount")
    return units


class LightWalletGateway(LightGateway):
    def wallet_fee(self, payload):
        if type(payload) is not dict or set(payload) != {"head_hash"} or not _hash(payload["head_hash"]):
            raise InvalidScope("Expected a wallet fee at the verified head")
        head = self._ready_head(payload["head_hash"], "wallet fee")
        info = self._call("getmempoolinfo")
        _wire(type(info) is dict and "minrelaytxfee" in info and "mempoolminfee" in info, "native wallet fee")
        fee = max(exact_atomic(info["minrelaytxfee"]), exact_atomic(info["mempoolminfee"]))
        self._ready_head(head["head_hash"], "wallet fee")
        return {"schema": "PGN_LIGHT_WALLET_FEE_V1", **head, "atomic_per_kvb": str(fee)}

    def wallet_activity(self, payload):
        fields = {"head_hash", "after", "after_hash", "script"}
        if (type(payload) is not dict or set(payload) != fields or not _hash(payload["head_hash"])
                or not _uint(payload["after"], 1 << 31) or not _hash(payload["after_hash"])
                or type(payload["script"]) is not str or OWN_SCRIPT.fullmatch(payload["script"]) is None):
            raise InvalidScope("Expected a bounded confirmed wallet activity cursor")
        head = self._ready_head(payload["head_hash"], "wallet activity")
        first, script = payload["after"], payload["script"]
        response = {"schema": "PGN_LIGHT_WALLET_ACTIVITY_V1", **head}
        if first > head["head_height"] or self._call("getblockhash", [first]) != payload["after_hash"]:
            self._ready_head(head["head_hash"], "wallet activity")
            return {**response, "rebase": True, "events": []}
        last = min(first + 24, head["head_height"])
        hashes = {self._call("getblockhash", [height]): height for height in range(first + 1, last + 1)}
        touched = self._call("getdescriptoractivity", [list(hashes), [f"raw({script})"], False]) if hashes else {"activity": []}
        _wire(type(touched) is dict and type(touched.get("activity")) is list and len(touched["activity"]) <= 256,
              "bounded wallet activity")
        events, coinbase_ids = [], {}
        for event in touched["activity"]:
            _wire(type(event) is dict and event.get("type") in ("receive", "spend") and
                  event.get("blockhash") in hashes and event.get("height") == hashes[event["blockhash"]],
                  "active wallet event")
            block, received = event["blockhash"], event["type"] == "receive"
            script_key = "output_spk" if received else "prevout_spk"
            txid = event.get("txid" if received else "spend_txid")
            outpoint = event.get("txid" if received else "prevout_txid")
            index = event.get("vout" if received else "prevout_vout")
            _wire(type(event.get(script_key)) is dict and event[script_key].get("hex") == script and
                  _hash(txid) and _hash(outpoint) and _uint(index, 1 << 32), "wallet event outpoint")
            if received and block not in coinbase_ids:
                detail = self._call("getblock", [block, 1])
                _wire(type(detail) is dict and detail.get("hash") == block and _uint(detail.get("time"), 1 << 63)
                      and type(detail.get("tx")) is list and bool(detail["tx"]) and _hash(detail["tx"][0]),
                      "wallet reward block")
                coinbase_ids[block] = detail["tx"][0], detail["time"]
            timelink = coinbase_ids.get(block)
            if timelink is None:
                header = self._call("getblockheader", [block])
                _wire(type(header) is dict and header.get("hash") == block and _uint(header.get("time"), 1 << 63),
                      "wallet spend time")
                timelink = "", header["time"]
            events.append({"type": event["type"], "height": hashes[block], "block": block, "time": timelink[1],
                           "txid": txid, "outpoint": outpoint, "index": index,
                           "amount_atomic": str(exact_atomic(event["amount"])),
                           "coinbase": received and txid == timelink[0]})
        end_hash = next(reversed(hashes), payload["after_hash"])
        self._ready_head(head["head_hash"], "wallet activity")
        return {**response, "rebase": False, "through": last, "through_hash": end_hash, "events": events}

    def wallet_coin(self, payload):
        if (type(payload) is not dict or payload.keys() != {"txid", "index", "script", "head_hash"}
                or not _hash(payload["txid"]) or not _hash(payload["head_hash"])
                or not _uint(payload["index"], 1 << 32)
                or not isinstance(payload["script"], str) or OWN_SCRIPT.fullmatch(payload["script"]) is None):
            raise InvalidScope("Expected an exact watched output")
        head = self._ready_head(payload["head_hash"], "wallet coin")
        selected = self._call("gettxout", [payload["txid"], payload["index"], True])
        if self._head() != head:
            raise HeadChanged("Core moved while observing the wallet output")
        coin = None
        if selected is not None:
            _wire(type(selected) is dict and selected.get("bestblock") == head["head_hash"]
                  and type(selected.get("scriptPubKey")) is dict and type(selected.get("coinbase")) is bool
                  and _uint(selected.get("confirmations"), head["head_height"] + 1), "wallet coin")
            if selected["scriptPubKey"].get("hex") == payload["script"]:
                coin = {"txid": payload["txid"], "index": payload["index"], "script": payload["script"],
                        "amount_atomic": str(exact_atomic(selected["value"])),
                        "confirmations": selected["confirmations"], "coinbase": selected["coinbase"]}
        return {"schema": "PGN_LIGHT_WALLET_COIN_V1", **head, "coin": coin}

    def wallet_submit(self, payload):
        if (type(payload) is not dict or payload.keys() != {"head_hash", "txid", "raw"}
                or not _hash(payload["head_hash"]) or not _hash(payload["txid"])
                or not isinstance(payload["raw"], str) or RAW.fullmatch(payload["raw"]) is None):
            raise InvalidScope("Expected a signed native transaction")
        head = self._ready_head(payload["head_hash"], "wallet payment")
        raw, txid = payload["raw"], payload["txid"]
        transaction = self._call("decoderawtransaction", [raw])
        _wire(type(transaction) is dict and transaction.get("txid") == txid, "signed transaction identity")
        try:
            present = self._call("getmempoolentry", [txid])
        except CoreObservationError:
            present = None
        if present is None:
            checks = self._call("testmempoolaccept", [[raw]])
            _wire(type(checks) is list and len(checks) == 1 and type(checks[0]) is dict
                  and checks[0].get("txid") == txid, "signed payment preflight")
            if checks[0].get("allowed") is not True:
                # A lost acknowledgement may be retried after the transaction
                # was mined. UTXO lookup also works on a node without txindex.
                outputs = transaction.get("vout")
                _wire(type(outputs) is list, "signed payment outputs")
                for index in range(len(outputs)):
                    coin = self._call("gettxout", [txid, index, False])
                    if (type(coin) is dict and coin.get("bestblock") == head["head_hash"]
                            and _uint(coin.get("confirmations"), head["head_height"] + 1)
                            and coin["confirmations"] > 0):
                        if self._head() != head:
                            raise HeadChanged("Core moved while confirming the saved payment")
                        return {"schema": "PGN_LIGHT_WALLET_SUBMIT_V1", **head, "txid": txid,
                                "state": "confirmed"}
                raise InvalidScope("Payment is not acceptable at this head")
            if self._head() != head:
                raise HeadChanged("Core moved before wallet payment")
            accepted = self._call("sendrawtransaction", [raw])
            _wire(accepted == txid, "relayed transaction identity")
        elif self._head() != head:
            raise HeadChanged("Core moved while replaying the wallet payment")
        return {"schema": "PGN_LIGHT_WALLET_SUBMIT_V1", **head, "txid": txid, "state": "relayed"}
