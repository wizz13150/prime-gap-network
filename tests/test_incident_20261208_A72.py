"""A72: simulate Windows trust discovery on an updater's very first HTTPS request."""
from contextlib import contextmanager
import importlib
import os
import sys
from types import SimpleNamespace
from unittest.mock import patch

from incident_update_path import UpdatePath
from tuf.api.exceptions import DownloadError
from urllib3.exceptions import SSLError


@contextmanager
def cold_helper(trust):
    with patch.dict(sys.modules, {"truststore": trust}):
        for part in ("cli", "client", "progress", "transport", "ranges"):
            sys.modules.pop("horizon_update_" + part, None)
        with patch.object(sys, "frozen", True, create=True), patch.object(os, "name", "nt"):
            helper = importlib.import_module("horizon_update_cli")
        yield helper


class FreshWindows(UpdatePath):
    def test_first_request_uses_native_chain_verification(self):
        events = []
        trust = SimpleNamespace(inject_into_ssl=lambda: events.append("windows-verifier"))

        def check(pool, url, timeout):
            if not events or events[0] != "windows-verifier":
                raise SSLError("the fresh root store has not discovered this issuer yet")
            events.append(url)

        with cold_helper(trust) as helper, self.wire(check) as urls:
            checked = self.call("check", fetch=False, helper=helper)
        self.assertEqual(urls[0], self.f.base+"2.root.json")
        self.assertEqual(events, ["windows-verifier", *urls])
        self.assertTrue(checked["publisher_authenticated"])
        self.assertEqual(checked["bootstrap_sha256"], self.repositories["testnet"]["root_sha256"])
        self.unchanged()

    def test_frozen_windows_requires_the_chain_provider(self):
        with self.assertRaises(ImportError):
            with cold_helper(None):
                pass
        self.unchanged()

    def test_refused_certificate_cannot_be_used(self):
        def refused(pool, url, timeout):
            raise SSLError("untrusted chain")

        with cold_helper(SimpleNamespace(inject_into_ssl=lambda: None)) as helper, self.wire(refused) as urls:
            with self.assertRaises(DownloadError):
                self.call("check", fetch=False, helper=helper)
        self.assertEqual(urls, [self.f.base+"2.root.json"])
        self.unchanged()
