"""The publisher must preserve the single compiled first contact (81 and 82)."""
from pathlib import Path
import json
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import build_component_bundle as builder
import check_first_contacts as contacts
import stage_component_bundle as stage


class ContactPolicyTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.context = dict(genesis_hash="5"*64, network="testnet", platform="windows-x86_64")

    def test_only_the_approved_seed_is_compiled(self):
        header = ROOT / "wallet/riecoin-core-upstream-v2606/src/pgn/first_contact_seeds.h"
        self.assertEqual(contacts.core_seeds(header.read_text(encoding="utf-8")),
                         [("57.129.193.218", 31569)])

    def test_network_descriptor_cannot_restore_an_issuer_or_relay(self):
        name = "EngineRuntime/network/bootstrap.json"
        path = self.root / name
        path.parent.mkdir(parents=True)
        checkpoint = dict(height=1, hash="a"*64)
        base = dict(schema="PGN_TESTNET_BOOTSTRAP_V1",
                    genesis=self.context["genesis_hash"], checkpoint=checkpoint)
        for platform in ("windows-x86_64", "linux-x86_64"):
            context = dict(self.context, platform=platform)
            paths = {name, builder.primary_programs(platform)["gpu"]}
            def validate(value):
                path.write_bytes(json.dumps(value).encode())
                builder.validate_network_bootstrap(self.root, paths, context)
            validate(base)
            for extra in (dict(tls=dict(host="relay.invalid", port=8443)),
                          dict(fallbacks=[dict(host="192.0.2.1", port=31569)]),
                          dict(checkpoint=dict(checkpoint, gateway="relay.invalid"))):
                with self.assertRaisesRegex(stage.StageError, "first contact"):
                    validate(dict(base, **extra))

    def test_core_descriptor_cannot_add_other_contacts(self):
        name = "Core/core-template.json"
        path = self.root / name
        path.parent.mkdir()
        image = b"inert"
        primary = builder.PRIMARY["core"]
        (self.root / primary).write_bytes(image)
        digest = stage.sha(image)
        deployment = dict(product="PGN Core", genesis_hash=self.context["genesis_hash"],
                          executable=Path(primary).name, executable_sha256=digest)
        row = dict(path=Path(primary).name, bytes=len(image), sha256=digest)
        def validate(**fields):
            config = dict(schema="PGN_CORE_BUNDLE_V1", deployment=dict(deployment, **fields), files=[row])
            path.write_bytes(json.dumps(config).encode())
            builder.validate_core_deployment(self.root, {name, primary}, self.context)
        allowed = "57.129.193.218:31569"
        validate(peers=[allowed])
        validate(peers=[])
        for bad in (dict(peers=[allowed, "192.0.2.1:31569"]), dict(peers=["57.129.193.218:8443"]),
                    dict(relay="relay.invalid"), dict(gateway="issuer.invalid")):
            with self.assertRaisesRegex(stage.StageError, "first contact"):
                validate(**bad)


if __name__ == "__main__":
    unittest.main()
