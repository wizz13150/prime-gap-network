"""D32 · 06b, test packaged descriptors against real builder and compiled seed input."""
import json
import unittest
from incident_updates_common import ROOT, Update, builder, core_package, stage
import check_first_contacts as contacts


class ReleaseContacts(Update):
    def setUp(self):
        super().setUp()
        self.admitted = []
        for platform in ('windows-x86_64', 'linux-x86_64'):
            root, bundle, check = core_package(self.f.root, platform)
            bundle['deployment']['peers'] = []
            check()
            for field in ('gateway', 'relay'):
                bundle['deployment'][field] = 'test.invalid'
                try:
                    check()
                except stage.StageError:
                    pass
                else:
                    self.admitted.append((platform, field))
                del bundle['deployment'][field]
            name = 'EngineRuntime/network/bootstrap.json'
            path = root / name
            path.parent.mkdir(parents=True)
            ctx = dict(network='testnet', genesis_hash='5' * 64, platform=platform)
            names = {name, builder.primary_programs(platform)['gpu']}
            doc = dict(schema='PGN_TESTNET_BOOTSTRAP_V1', genesis=ctx['genesis_hash'],
                       checkpoint=dict(height=1, hash='a' * 64))
            path.write_bytes(json.dumps(doc).encode())
            builder.validate_network_bootstrap(root, names, ctx)
            path.write_bytes(json.dumps(dict(doc, tls=dict(host='relay.invalid', port=8443))).encode())
            try:
                builder.validate_network_bootstrap(root, names, ctx)
            except stage.StageError:
                pass
            else:
                self.admitted.append((platform, 'bootstrap'))

    def test_contact_source_unique(self):
        header = ROOT / 'wallet/riecoin-core-upstream-v2606/src/pgn/first_contact_seeds.h'
        self.assertEqual(contacts.core_seeds(header.read_text('utf-8')), [('82.66.203.169', 31569)])

    @unittest.expectedFailure
    def test_defaut_ouvert_d32_les_descripteurs_ne_retablissent_pas_de_relais(self):
        self.assertEqual(self.admitted, [])
