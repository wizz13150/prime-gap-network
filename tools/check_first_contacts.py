"""Check every first-contact address of a release before it ships (plan 81, section 17).

A node that knows no peer yet reaches the network through the addresses in its
bootstrap.json: the main TLS entry, then the fallbacks. If they are all down, a
new node stays cut off. This tool checks, for each address:
  - it answers (TCP connect within the timeout, with the time it took);
  - its TLS certificate is valid for that exact host name (the bridge refuses
    an unverified TLS entry, see src/wallet/peer_bootstrap.h);
  - how many days the certificate has left (a renewal with a new key used to
    cut every miner: task TL).
It also flags a release that ships fewer addresses than recommended (4 at least,
on different machines and networks).

Since plan 81 the first contacts are compiled into the Core (pgn/first_contact_seeds.h) and a
node reaches them directly on the P2P port, without TLS. Check those with --core-seeds: each
address must accept a TCP connection, and the release should list several distinct hosts, so
that the network does not depend on one machine (S71, point 5).

Usage: py -3 tools/check_first_contacts.py <bootstrap.json> [--timeout 8] [--min-days 20] [--min-entries 4]
       py -3 tools/check_first_contacts.py --core-seeds <first_contact_seeds.h> [--timeout 8] [--min-entries 4]
Exit code 0 when every address passes, 1 otherwise. Prints one line per address
and a JSON summary on the last line.
"""

import argparse
import datetime as dt
import ipaddress
import json
import re
import socket
import ssl
import sys
import time

SCHEMA = "PGN_TESTNET_BOOTSTRAP_V1"


def entries(descriptor):
    """The addresses a node tries, in order: the TLS entry, then each fallback."""
    if type(descriptor) is not dict or descriptor.get("schema") != SCHEMA:
        raise ValueError("Not a %s descriptor" % SCHEMA)
    found = [descriptor.get("tls")] + list(descriptor.get("fallbacks") or [])
    result = []
    for entry in found:
        if (type(entry) is not dict or type(entry.get("host")) is not str or not entry["host"]
                or type(entry.get("port")) is not int or not 0 < entry["port"] < 65536):
            raise ValueError("Invalid bootstrap address: %r" % (entry,))
        result.append((entry["host"], entry["port"]))
    return result


def core_seeds(text):
    """The (host, port) pairs serialized in the Core's first_contact_seeds.h (BIP155 address bytes).

    Each record is: network id, address length, address bytes, then the port in big-endian order.
    Only IPv4 (1, 4 bytes) and IPv6 (2, 16 bytes) are expected; anything else is refused.
    """
    body = text.split("return {", 1)
    if len(body) != 2 or "};" not in body[1]:
        raise ValueError("No seed list in this file")
    data = bytes(int(value, 16) for value in re.findall(r"0x([0-9a-fA-F]{2})\b", re.sub(r"//[^\n]*", "", body[1].split("};", 1)[0])))
    result, at = [], 0
    while at < len(data):
        if at + 2 > len(data):
            raise ValueError("Truncated seed record")
        network, size = data[at], data[at + 1]
        if (network, size) not in ((1, 4), (2, 16)) or at + 2 + size + 2 > len(data):
            raise ValueError("Unsupported or truncated seed record")
        raw = data[at + 2:at + 2 + size]
        host = str(ipaddress.IPv4Address(raw) if network == 1 else ipaddress.IPv6Address(raw))
        port = int.from_bytes(data[at + 2 + size:at + 4 + size], "big")
        if not 0 < port < 65536:
            raise ValueError("Invalid seed port")
        result.append((host, port))
        at += 4 + size
    if not result:
        raise ValueError("The Core lists no first contact")
    return result


def check_tcp(host, port, timeout):
    """One compiled first contact: it must accept a TCP connection on its P2P port."""
    started = time.monotonic()
    report = {"host": host, "port": port, "ok": False}
    try:
        with socket.create_connection((host, port), timeout=timeout):
            report["connect_seconds"] = round(time.monotonic() - started, 3)
    except OSError as error:
        report["reason"] = "unreachable: %s" % (error.strerror or error.__class__.__name__)
        return report
    report["ok"] = True
    return report


def days_left(not_after, now=None):
    """Days until a certificate's notAfter (the ssl module's text form)."""
    end = dt.datetime.fromtimestamp(ssl.cert_time_to_seconds(not_after), dt.timezone.utc)
    now = now or dt.datetime.now(dt.timezone.utc)
    return (end - now).total_seconds() / 86400.0


def check(host, port, timeout, min_days, context=None):
    """One address: a dict with ok, seconds, days_left and the reason when it fails."""
    context = context or ssl.create_default_context()
    started = time.monotonic()
    report = {"host": host, "port": port, "ok": False}
    try:
        with socket.create_connection((host, port), timeout=timeout) as raw:
            report["connect_seconds"] = round(time.monotonic() - started, 3)
            with context.wrap_socket(raw, server_hostname=host) as tls:
                certificate = tls.getpeercert()
                report["tls_seconds"] = round(time.monotonic() - started, 3)
                report["tls_version"] = tls.version()
    except ssl.SSLCertVerificationError as error:
        report["reason"] = "certificate not valid for this host: %s" % error.verify_message
        return report
    except (OSError, ssl.SSLError) as error:
        report["reason"] = "unreachable: %s" % (error.strerror or error.__class__.__name__)
        return report
    left = days_left(certificate["notAfter"])
    report["days_left"] = round(left, 1)
    if left < min_days:
        report["reason"] = "certificate expires in %.0f days" % left
        return report
    report["ok"] = True
    return report


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("bootstrap", nargs="?")
    parser.add_argument("--core-seeds", help="the Core's pgn/first_contact_seeds.h")
    parser.add_argument("--timeout", type=float, default=8.0)
    parser.add_argument("--min-days", type=float, default=20.0)
    parser.add_argument("--min-entries", type=int, default=4)
    args = parser.parse_args(argv)
    if (args.bootstrap is None) == (args.core_seeds is None):
        parser.error("give either a bootstrap.json or --core-seeds")
    if args.core_seeds:
        with open(args.core_seeds, "rb") as handle:
            addresses = core_seeds(handle.read().decode("utf-8"))
        reports = [check_tcp(host, port, args.timeout) for host, port in addresses]
    else:
        with open(args.bootstrap, "rb") as handle:
            addresses = entries(json.loads(handle.read().decode("utf-8")))
        reports = [check(host, port, args.timeout, args.min_days) for host, port in addresses]
    for report in reports:
        state = "OK  " if report["ok"] else "FAIL"
        if not report["ok"]:
            detail = report["reason"]
        elif "tls_seconds" in report:
            detail = "%.2f s, certificate valid %.0f more days" % (report["tls_seconds"], report["days_left"])
        else:
            detail = "%.2f s, accepts connections" % report["connect_seconds"]
        print("%s %s:%d  %s" % (state, report["host"], report["port"], detail))
    hosts = {host for host, _ in addresses}
    few = len(hosts) < args.min_entries
    if few:
        print("TOO FEW: %d distinct host(s), at least %d recommended" % (len(hosts), args.min_entries))
    passed = all(report["ok"] for report in reports)
    print(json.dumps({"passed": passed, "distinct_hosts": len(hosts), "enough_hosts": not few,
                      "addresses": reports}, sort_keys=True))
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
