"""Bind a Work endpoint's TLS key to an issuer on the current native plan."""

from hashlib import sha256
from http.client import HTTPException, HTTPSConnection
from ipaddress import ip_address
import json
import ssl
from urllib.parse import urlsplit

from ticket_intent import _id, _script, scoped_audit_challenge


SCHEMA = "PGN_GOLD_WORK_IDENTITY_V1"
FIELDS = {"schema", "genesis", "head", "anchor", "actor", "origin", "pin"}
DEFAULT_WORK_PORT = 30330
MAX_IDENTITY_REPLY = 16384


def challenge(identity):
    payload = (SCHEMA + "\n" + json.dumps(identity, sort_keys=True, separators=(",", ":"), ensure_ascii=True)).encode("ascii")
    return scoped_audit_challenge(identity["genesis"], sha256(payload).hexdigest(), identity["head"], identity["actor"])


def signed_identity(genesis, head, anchor, actor, origin, pin, sign):
    identity = dict(schema=SCHEMA, genesis=genesis, head=head, anchor=anchor,
                    actor=actor, origin=origin, pin=pin)
    return {**identity, "signature": sign(actor, challenge(identity))}


def verified_identity(value, genesis, head, anchor, actors, certificate_pin, verify):
    if type(value) is not dict or set(value) != FIELDS | {"signature"}:
        return None
    identity = {key: value[key] for key in FIELDS}
    if (identity["schema"] != SCHEMA or (identity["genesis"], identity["head"], identity["anchor"]) != (genesis, head, anchor)
            or identity["actor"] not in actors or identity["pin"] != certificate_pin
            or type(identity["origin"]) is not str or len(identity["origin"]) > 300
            or type(value["signature"]) is not str or len(value["signature"]) > 2048):
        return None
    _id(certificate_pin)
    _script(identity["actor"])
    if not verify(identity["actor"], value["signature"], challenge(identity)):
        return None
    return identity["origin"], identity["pin"]


def probe_native_work_peer(host, port, *, genesis, head, anchor, actors, verify, timeout=1.0):
    """Fetch only public identity material, then authenticate it against native Core."""
    from light_work_client import LightWorkClient

    candidate = ip_address(host)
    if candidate.is_unspecified or candidate.is_multicast or not 1 <= port <= 65535:
        return None
    # This first request carries no credentials or ticket. Its certificate is
    # accepted for Work traffic only after verification by a native plan key.
    bootstrap = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    bootstrap.check_hostname = False
    bootstrap.verify_mode = ssl.CERT_NONE
    https = HTTPSConnection(str(candidate), port, context=bootstrap, timeout=timeout)
    try:
        https.connect()
        certificate = https.sock.getpeercert(binary_form=True)
        https.request("GET", "/v1/status", headers={"Connection":"close"})
        reply = https.getresponse()
        if reply.status != 200:
            return None
        packet = reply.read(MAX_IDENTITY_REPLY + 1)
        if len(packet) > MAX_IDENTITY_REPLY:
            return None
        try:
            status = json.loads(packet)
        except (ValueError, RecursionError):
            # Not JSON, not UTF-8, or nested deep enough to exhaust the parser: not a Work peer.
            return None
        endpoint = LightWorkClient.verified_peer_endpoint(status, certificate, genesis, head, anchor, actors, verify)
        if endpoint is None:
            return None
        origin = urlsplit(endpoint[0])
        if origin.hostname != str(candidate) or (origin.port or 443) != port:
            return None
        return endpoint, ssl.DER_cert_to_PEM_cert(certificate)
    except HTTPException:
        return None
    finally:
        https.close()
