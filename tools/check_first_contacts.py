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

Usage: py -3 tools/check_first_contacts.py <bootstrap.json> [--timeout 8] [--min-days 20] [--min-entries 4]
Exit code 0 when every address passes, 1 otherwise. Prints one line per address
and a JSON summary on the last line.
"""

import argparse
import datetime as dt
import json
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
    parser.add_argument("bootstrap")
    parser.add_argument("--timeout", type=float, default=8.0)
    parser.add_argument("--min-days", type=float, default=20.0)
    parser.add_argument("--min-entries", type=int, default=4)
    args = parser.parse_args(argv)
    with open(args.bootstrap, "rb") as handle:
        addresses = entries(json.loads(handle.read().decode("utf-8")))
    reports = [check(host, port, args.timeout, args.min_days) for host, port in addresses]
    for report in reports:
        state = "OK  " if report["ok"] else "FAIL"
        detail = ("%.2f s, certificate valid %.0f more days" % (report["tls_seconds"], report["days_left"])
                  if report["ok"] else report["reason"])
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
