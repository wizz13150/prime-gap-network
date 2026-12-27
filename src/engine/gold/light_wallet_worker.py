"""One user-initiated wallet operation with a locally protected testnet key."""

import json
import os
import re
import sqlite3
import subprocess
import sys

from gold_chain_rules import reward_confirmations
from light_work_client import LightWorkClient, WorkConnectionError
from light_wallet_history import MAX_PAYMENT_INPUTS, confirmed_wallet_summary
from pgn_session import SessionControllerBusy, SessionControllerLock, atomic_bytes


HASH = re.compile(r"[0-9a-f]{64}")
SCRIPT = re.compile(r"0014[0-9a-f]{40}")
SIGNABLE = re.compile(r"PGN/UNAPPROVED/SCRIPT-WORK/1:[0-9a-f]{64}")
RECIPIENT = re.compile(r"tpgn(?:1[a-z0-9]{8,85}|[1-9A-HJ-NP-Za-km-z]{33})")
SIGNED = re.compile(r"(?:[0-9a-f]{2}){1,1536}")
AMOUNT = re.compile(r"(0|[1-9][0-9]{0,18})")


class WalletError(Exception):
    pass


def read_request(stream):
    raw = stream.readline(53249)
    if not raw.endswith(b"\n") or len(raw) > 53248:
        raise WalletError("Invalid wallet request.")
    value = json.loads(raw)
    if type(value) is not dict or len(raw) > 4096 and value.get("operation") not in ("sign_social", "sign_public_name", "sign_profile_binding"):
        raise WalletError("Invalid wallet request.")
    return value


def atomic_amount(value):
    if not isinstance(value, str) or not AMOUNT.fullmatch(value) or int(value) > 10**18:
        raise WalletError("Invalid PGN amount.")
    return int(value)


def protected_key_path(state):
    return state / ("work-key.dpapi" if os.name == "nt" else "work-key.secret-ref")


class Wallet:
    def __init__(self, state, bundle, genesis):
        self.vault = protected_key_path(state)
        self.outbox = state / "wallet-payment.json"
        self.signer = bundle / "light" / ("pgn-light-key-provider.exe" if os.name == "nt" else "pgn-light-key-provider")
        self.genesis = genesis
        self.history = state / "wallet-history.sqlite"

    # The provider is a local helper process. On a loaded computer it can start late: a timeout is not a refusal,
    # so the same operation is asked once more with a longer delay before it counts as an error (bench lot 140-144,
    # 19 Dec 2026: a 15 s timeout under load made the Light Miner exit while it was asking for audits).
    # Asking twice is harmless: --sign of the same scope only signs it again, and the key operations are read-only
    # except --create-key, which never runs here when the key file exists.
    TIMEOUTS = (15, 60)

    def local(self, operation, argument, data=b""):
        for attempt, timeout in enumerate(self.TIMEOUTS):
            try:
                return subprocess.run([self.signer, operation, argument], input=data, capture_output=True,
                                      check=True, timeout=timeout,
                                      creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)).stdout.decode("ascii").strip()
            except subprocess.TimeoutExpired as error:
                if operation != "--create-key" and attempt + 1 < len(self.TIMEOUTS):
                    continue
                raise WalletError("The local wallet provider rejected the operation.") from error
            except (OSError, UnicodeError, subprocess.SubprocessError) as error:
                raise WalletError("The local wallet provider rejected the operation.") from error

    def identity(self, create=False):
        if not self.vault.is_file():
            if not create:
                return {}
            self.local("--create-key", self.vault)
        address = self.local("--public-address", self.vault)
        script = self.local("--public-script", self.vault)
        if not address.startswith("tpgn1") or not SCRIPT.fullmatch(script):
            raise WalletError("The protected testnet wallet could not be verified.")
        return {"address": address, "script": script}

    def sign_work(self, script, challenge):
        # The key provider's own rule (SignWork in native_work_signer.cpp), told here so that a stand-in cannot hide it.
        if not SCRIPT.fullmatch(script) or not SIGNABLE.fullmatch(challenge):
            raise ValueError("Invalid protected Work signing scope.")
        try:
            signature = self.local("--sign", self.vault, f"{script}\n{challenge}\n".encode("ascii"))
        except WalletError as error:
            raise RuntimeError("The local key provider could not sign Work.") from error
        if not re.fullmatch(r"[A-Za-z0-9+/]{1,2048}={0,2}", signature):
            raise ValueError("The local key provider returned an invalid Work signature.")
        return signature

    def client(self):
        if "PGN_HORIZON_LIGHT_CA" in os.environ:
            os.environ["SSL_CERT_FILE"] = os.environ["PGN_HORIZON_LIGHT_CA"]
        return LightWorkClient(os.environ["PGN_HORIZON_LIGHT_ORIGIN"], self.genesis,
                               os.environ["PGN_HORIZON_LIGHT_PIN"],
                               fallbacks=LightWorkClient.configured_fallbacks())

    def coin(self, client, txid, index, script, head=None):
        if not isinstance(txid, str) or not HASH.fullmatch(txid) or type(index) is not int or not 0 <= index < 2**32:
            raise WalletError("Enter a transaction ID and its output index.")
        if head is None:
            head = client.status()
        if not head["ready"]:
            raise WalletError("The Full Node is still synchronizing.")
        scope = {"txid": txid, "index": index, "script": script, "head_hash": head["head_hash"]}
        response = client._exchange("POST", "/v1/wallet-coin", "PGN_LIGHT_WALLET_COIN_V1", scope)
        selected = response.get("coin")
        if not response["ready"] or response["head_hash"] != head["head_hash"]:
            raise WalletError("The network head changed. Check the output again.")
        if selected is None:
            raise WalletError("This output is unavailable or belongs to a different wallet.")
        if (type(selected) is not dict or selected.get("txid") != txid or selected.get("index") != index
                or selected.get("script") != script or type(selected.get("confirmations")) is not int
                or type(selected.get("coinbase")) is not bool):
            raise WalletError("The Full Node returned an unexpected output.")
        if atomic_amount(selected.get("amount_atomic")) <= 0 or selected["confirmations"] < (
                reward_confirmations(self.genesis, head.get("median_time")) if selected["coinbase"] else 1):
            raise WalletError("The selected output is not mature and confirmed.")
        return {**selected, "head_hash": response["head_hash"]}

    def reviewed_coins(self, client, head, script, entries):
        if type(entries) is not list or not 1 <= len(entries) <= MAX_PAYMENT_INPUTS:
            raise WalletError("Review the outputs for this payment again.")
        seen, selected = set(), []
        for entry in entries:
            if type(entry) is not dict or set(entry) != {"txid", "index", "amount_atomic"}:
                raise WalletError("Invalid reviewed wallet output.")
            coin = self.coin(client, entry["txid"], entry["index"], script, head)
            outpoint = coin["txid"], coin["index"]
            if outpoint in seen or coin["amount_atomic"] != entry["amount_atomic"]:
                raise WalletError("A reviewed output changed. Review the payment again.")
            selected.append(coin)
            seen.add(outpoint)
        return selected

    def pending(self):
        try:
            with self.outbox.open("rb") as stream:
                saved = read_request(stream)
                if stream.read(1):
                    raise WalletError("The saved payment is invalid.")
        except FileNotFoundError:
            return None
        if (saved.get("genesis") != self.genesis or saved.get("status") not in ("pending", "relayed", "confirmed")
                or not isinstance(saved.get("txid"), str) or not HASH.fullmatch(saved["txid"])
                or not isinstance(saved.get("raw"), str) or not SIGNED.fullmatch(saved["raw"])):
            raise WalletError("The saved payment is invalid.")
        return saved

    def save(self, payment):
        atomic_bytes(self.outbox, json.dumps(payment, separators=(",", ":")).encode("ascii") + b"\n")

    def submit(self, client, saved, head_hash):
        try:
            response = client._exchange("POST", "/v1/wallet-submit", "PGN_LIGHT_WALLET_SUBMIT_V1",
                                        {"raw": saved["raw"], "txid": saved["txid"], "head_hash": head_hash})
            state = response.get("state")
            if (response.get("txid") != saved["txid"] or state not in ("relayed", "confirmed")
                    or response["head_hash"] != head_hash or not response["ready"]):
                raise WorkConnectionError("Unexpected broadcast result")
            self.save({**saved, "status": state})
        except (OSError, WorkConnectionError) as error:
            raise WalletError("Payment saved. Retry to check or relay the same transaction.") from error
        return {"txid": saved["txid"], "payment_state": state}

    def perform(self, request):
        operation = request.get("operation")
        if operation not in ("identity", "create", "summary", "quote", "coin", "pay", "retry",
                             "social_identity", "sign_social", "sign_public_name", "sign_profile_binding"):
            raise WalletError("Unknown wallet operation.")
        identity = self.identity(create=operation == "create")
        saved = self.pending()
        if operation in ("identity", "create"):
            return {**identity, "pending": bool(saved and saved["status"] == "pending")}
        if operation == "summary" and not identity:
            return {"pending": False}
        if not identity:
            raise WalletError("Create a wallet first.")
        if operation == "social_identity":
            return {"script": identity["script"], "address": self.local("--social-address", self.vault)}
        if operation == "sign_social":
            message = request.get("message_hex")
            if (type(message) is not str or not 128 <= len(message) <= 49152 or len(message) % 2 or
                    re.fullmatch(r"[0-9a-f]+", message) is None or request.get("script") != identity["script"]):
                raise WalletError("Invalid protected Social signing request.")
            wire = "\n".join((identity["script"], self.genesis, message, "")).encode("ascii")
            return {"signature": self.local("--sign-social", self.vault, wire)}
        if operation in ("sign_public_name", "sign_profile_binding"):
            certificate = request.get("certificate")
            side = request.get("side")
            if (not isinstance(certificate, str) or not 1 <= len(certificate) <= 24576
                    or not certificate.isascii() or not certificate.isprintable()
                    or side not in (("operator",) if operation == "sign_profile_binding" else ("operator", "social"))
                    or request.get("script") != identity["script"]):
                raise WalletError("Invalid public name consent request.")
            wire = "\n".join((self.genesis, side, certificate, "")).encode("ascii")
            mode = "--sign-profile-binding" if operation == "sign_profile_binding" else "--sign-public-name"
            return {"signature": self.local(mode, self.vault, wire)}
        client = self.client()
        if operation == "summary":
            return {**identity, "summary": confirmed_wallet_summary(self.history, client, identity["script"]),
                    "pending": bool(saved and saved["status"] == "pending")}
        if operation == "quote":
            if saved and saved["status"] == "pending":
                raise WalletError("Retry the saved payment before creating another.")
            amount = atomic_amount(request.get("amount_atomic"))
            if not amount:
                raise WalletError("Enter a positive amount.")
            recipient = request.get("recipient")
            if not isinstance(recipient, str) or not RECIPIENT.fullmatch(recipient):
                raise WalletError("Enter a valid testnet recipient address.")
            self.local("--recipient-script", recipient)
            head = client.status()
            terms = client._exchange("POST", "/v1/wallet-fee", "PGN_LIGHT_WALLET_FEE_V1",
                                     {"head_hash": head["head_hash"]})
            if not terms["ready"] or terms["head_hash"] != head["head_hash"]:
                raise WalletError("The network changed. Review the payment again.")
            rate = atomic_amount(terms.get("atomic_per_kvb"))

            def fee_for_inputs(count):
                # Conservative ceiling for two outputs and P2WPKH inputs.
                return (rate * (200 + (count - 1) * 69) + 999) // 1000

            summary = confirmed_wallet_summary(self.history, client, identity["script"], (amount, fee_for_inputs))
            if summary["scanned_through"] != summary["chain_height"]:
                raise WalletError("The wallet is still reading confirmed activity.")
            if "selected" not in summary:
                raise WalletError("The amount and fee are unavailable within the wallet's eight-input limit.")
            if summary["head_hash"] != terms["head_hash"]:
                raise WalletError("The network changed. Review the payment again.")
            inputs = summary["selected"]
            coins = self.reviewed_coins(client, head, identity["script"], inputs)
            fee = fee_for_inputs(len(coins))
            return {"quote": {"inputs": inputs, "head_hash": head["head_hash"],
                              "recipient": recipient, "amount_atomic": str(amount), "fee_atomic": str(fee),
                              "input_atomic": str(sum(atomic_amount(coin["amount_atomic"]) for coin in coins))}}
        if operation == "retry":
            if not saved:
                raise WalletError("There is no saved payment to retry.")
            summary = confirmed_wallet_summary(self.history, client, identity["script"], confirm_txid=saved["txid"])
            if summary.get("confirmed_payment"):
                self.save({**saved, "status": "confirmed"})
                return {"txid": saved["txid"], "payment_state": "confirmed"}
            return self.submit(client, saved, client.status()["head_hash"])
        if operation == "pay" and saved and saved["status"] == "pending":
            raise WalletError("Retry the saved payment before creating another.")
        if operation == "coin":
            return {"coin": self.coin(client, request.get("txid"), request.get("index"), identity["script"])}
        head = client.status()
        if request.get("head_hash") != head["head_hash"]:
            raise WalletError("The network changed. Review the payment again.")
        inputs = request.get("inputs")
        if inputs is None and "txid" in request:
            inputs = [{"txid": request.get("txid"), "index": request.get("index"),
                       "amount_atomic": request.get("input_atomic")}]
        coins = self.reviewed_coins(client, head, identity["script"], inputs)
        total = sum(atomic_amount(coin["amount_atomic"]) for coin in coins)
        if atomic_amount(request.get("input_atomic")) != total:
            raise WalletError("The reviewed outputs changed. Check and approve them again.")
        amount = atomic_amount(request.get("amount_atomic"))
        fee = atomic_amount(request.get("fee_atomic"))
        if not 0 < amount <= total - fee:
            raise WalletError("The selected outputs do not cover the payment and fee.")
        recipient = request.get("recipient")
        if not isinstance(recipient, str) or not RECIPIENT.fullmatch(recipient):
            raise WalletError("Enter a valid testnet recipient address.")
        destination = self.local("--recipient-script", recipient)
        data = [str(len(coins))]
        for coin in coins:
            data.extend((coin["txid"], str(coin["index"]), coin["amount_atomic"]))
        data.extend((destination, str(amount), str(fee)))
        signed = json.loads(self.local("--sign-wallet-payment-batch", self.vault,
                                       ("\n".join(data) + "\n").encode("ascii")))
        if not HASH.fullmatch(signed["txid"]) or not SIGNED.fullmatch(signed["raw"]):
            raise WalletError("The local signer returned an invalid payment.")
        saved = {**signed, "status": "pending", "genesis": self.genesis}
        self.save(saved)
        return self.submit(client, saved, head["head_hash"])


def run_wallet(state, bundle, genesis):
    lock = None
    wallet = None
    result = None
    try:
        request = read_request(sys.stdin.buffer)
        supervisor = state / "wallet-supervisor"
        supervisor.mkdir(parents=True, exist_ok=True)
        lock = SessionControllerLock(supervisor)
        wallet = Wallet(state, bundle, genesis)
        result = wallet.perform(request)
    except WalletError as error:
        result = {"error": str(error)}
    except SessionControllerBusy:
        result = {"error": "The wallet is already handling a request."}
    except (KeyError, OSError, TypeError, ValueError, sqlite3.Error, WorkConnectionError):
        result = {"error": "The protected wallet or configured Full Node is unavailable."}
    finally:
        if wallet is not None and result is not None and "error" in result:
            try:
                saved = wallet.pending()
                result["pending"] = bool(saved and saved["status"] == "pending")
            except (OSError, TypeError, ValueError, WalletError):
                result["pending"] = True
        if lock is not None:
            lock.release()
    print(json.dumps({"schema": "PGN_LIGHT_WALLET_RESULT_V1", **result}), flush=True)
    return 1 if "error" in result else 0
