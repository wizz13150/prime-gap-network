"""Daily renewals and two releases on an offline transport, RAM-only signers."""
from unittest.mock import patch
import unittest

import test_update_freshness as freshness


class AUP4(unittest.TestCase):
    def test_signed_88_renewed_five_times_then_89_and_old_replay(self):
        p = freshness.publisher
        signers = {role: p.CryptoSigner.generate_ed25519() for role in p.ROLES}
        store = dict(network='testnet', genesis_hash='5' * 64)

        def init(path, network, genesis):
            self.assertEqual((network, genesis), (store['network'], store['genesis_hash']))
            path.mkdir()
            expires = freshness.datetime.now(freshness.timezone.utc) + 360 * freshness.DAY
            root = p.Metadata(p.Root(version=1, expires=expires, consistent_snapshot=True))
            for role, signer in signers.items():
                root.signed.add_key(signer.public_key, role)
            root.sign(signers['root'])
            raw = root.to_bytes(p.JSONSerializer(compact=True))
            (path / 'root.json').write_bytes(raw)
            store['root_sha256'] = freshness.digest(raw)
            return raw

        f = freshness.FreshnessTests()
        with patch.object(p, 'initialize_keys', init), patch.object(
                p, '_signer', side_effect=lambda path, role: (signers[role], store)):
            f.setUp()
            self.addCleanup(f.tearDown)
            f.release(88)
            for name in ('daily', 'offline'):
                self.assertEqual(f.tuf_client(name)['timestamp'], 88)
            for day in range(1, 6):
                f.renew(f.start + day * freshness.DAY)
                self.assertEqual(f.tuf_client('daily')['timestamp'], 88 + day)
            key = freshness.META + 'timestamp.json'
            old = f.transport.files[key]
            f.release(89, f.start + 6 * freshness.DAY)
            for name in ('offline', 'daily'):
                self.assertEqual(f.tuf_client(name), dict(timestamp=94, snapshot=89, targets=89))
                f.horizon_client(name)
            f.transport.files[key] = old
            with self.assertRaises(freshness.BadVersionNumberError):
                f.tuf_client('daily')
