"""C18. Offline Linux check against the actual signed 112 and 113 target lists.

The Linux catalogue and the old installer's files are unavailable. This test
stops at the missing catalogue and must not imply that Qt selected an update,
that the archive was downloaded, or that the original incident was reproduced.
The window of the application has its own test (component_updates_dialog_test).
No signer, program from a package, installed profile or network is used.
"""
from datetime import datetime, timezone
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "src/update"), str(ROOT / "tools")]
from tuf.api.exceptions import DownloadHTTPError, ExpiredMetadataError, LengthOrHashMismatchError
from tuf.ngclient.fetcher import FetcherInterface
from tuf.ngclient._internal import trusted_metadata_set
import horizon_update_cli as cli


GENESIS = "093328ec9407c5dcc8ded42988d83b83e9bb20310c7bb9ede44045299e1ef0d5"
ROOT_SHA = "e02d7d1315d18492a85f667d6956f86b93cd9d3a22b9dcfe5ca78935ac87d5a3"
CATALOG = {
    112: "383db3812138bcdaa93abb3e84cfe00d1862a69572b3345ae2173f79c906f31f",
    113: "7dfc28fd315f5e7c17262145a9dee226d998dc7ed0bacc1779604406f9a00044",
}
META = "https://updates.invalid/metadata/"
TARGETS = "https://updates.invalid/targets/"
# Public signed JSON bytes under updates/gold-testnet-093328ec9407c5dc/metadata/.
# The root is deliberately supplied by the production updater's pinned bootstrap.
DOCUMENTS = {
    # 37ebeb4ae53e2be812d07c6dc1672dff60407077
    112: {
        'timestamp.json': b'{"signatures":[{"keyid":"a0284fe782314b25d2b3ef3d112749f3b77bb6d9843b5f34d263420cc212e6e8","sig":"fc0d0c8cf6dded2f0c1d78ae46f6fc1a13c9f89afec504f015d4df85c76aaf694a9fc957265d668200e6b8268ef85c64521455eb57e6f98ae73964cae9e25d02"}],"signed":{"_type":"timestamp","expires":"2026-12-25T00:17:19Z","meta":{"snapshot.json":{"hashes":{"sha256":"c3900ad8fdbac8ca68025b5ca0665df38918ba3f1c1e488bd3552bae129b2358"},"length":471,"version":112}},"spec_version":"1.0.31","version":112}}',
        '112.snapshot.json': b'{"signatures":[{"keyid":"8321c27ed42aec79892b53d55b7325ab46303fbfa1dc20a9d15334c66dbd9e6d","sig":"943ab49116c95417b833cb692a87ef9ddb013ddcc4b7f81b8fef71d5e8bb626ee63c682f017729e444024757b1bf94f950daad7d52e5b0d989211c043e88360b"}],"signed":{"_type":"snapshot","expires":"2027-01-10T00:17:19Z","meta":{"targets.json":{"hashes":{"sha256":"142fa6feae16f0d23d6258749fe1e875c516bdccece656006d225a1696c4954b"},"length":870,"version":112}},"spec_version":"1.0.31","version":112}}',
        '112.targets.json': b'{"signatures":[{"keyid":"2f3140aa48dec8bcdf0a872a5b49d62d07b72d3fe493f71a4e0797168ab87cfc","sig":"fc45bab45b8efecb69851892ec908391985d98614fe3862104db0eb725710ab10cf19e801559b1f9044be78142b5e2f8423193d27e585c6a9aa292b0fe114f03"}],"signed":{"_type":"targets","expires":"2027-03-11T00:17:19Z","spec_version":"1.0.31","targets":{"components-112.zip":{"hashes":{"sha256":"644a75f8fbf4058bc806f607eddb7b4fcb910cc7a1d86778d3c1f95a978f905c"},"length":291577000},"components-linux-x86_64-112.zip":{"hashes":{"sha256":"79bada1d14d7dabd239d53dbce251ec9cb647e6653864e7ec34c8375ad757990"},"length":238208536},"components-linux-x86_64.json":{"hashes":{"sha256":"383db3812138bcdaa93abb3e84cfe00d1862a69572b3345ae2173f79c906f31f"},"length":49323},"components.json":{"hashes":{"sha256":"76a007a67ff8db791e90b4172512c5138cfce9ba3f7e9645a364971f04ff16a5"},"length":73468}},"version":112}}',
    },
    # 95277730a417a65226d11c8afa859375348a94b4
    113: {
        'timestamp.json': b'{"signatures":[{"keyid":"a0284fe782314b25d2b3ef3d112749f3b77bb6d9843b5f34d263420cc212e6e8","sig":"c83b0f3fcf3d2e44b315cbdc3ebfc26ee75be0c183816bd571ee63c34efa644925f2fc1112e3bbd251bc0f6c271bc30580832be2aafe16c5799ebc0762f3f10f"}],"signed":{"_type":"timestamp","expires":"2026-12-25T01:35:09Z","meta":{"snapshot.json":{"hashes":{"sha256":"0c636eeaebf5317975bff416e6d6593c1fe8b1b8e856e3fe21e4cc1b38347a25"},"length":471,"version":113}},"spec_version":"1.0.31","version":113}}',
        '113.snapshot.json': b'{"signatures":[{"keyid":"8321c27ed42aec79892b53d55b7325ab46303fbfa1dc20a9d15334c66dbd9e6d","sig":"6e47fa7239df58e99ee3ef8f7506c3e7f8cdaeab96cf82e1836dced01490948f309c884c8df279e5164c7388f53ff10ac22540a8eac87d1de664555988b52908"}],"signed":{"_type":"snapshot","expires":"2027-01-10T01:35:09Z","meta":{"targets.json":{"hashes":{"sha256":"b0bc7949c6a1f79c413c74590f8d4e8347cb369dd474362d549c65d68e73fea9"},"length":870,"version":113}},"spec_version":"1.0.31","version":113}}',
        '113.targets.json': b'{"signatures":[{"keyid":"2f3140aa48dec8bcdf0a872a5b49d62d07b72d3fe493f71a4e0797168ab87cfc","sig":"bd849b183ec89d925d41dc50dc9ee238af750b3533a25c5b66e54285e847d621292f201895311ed140493769ef42f10413a1228e32736aa30fd9837144a56609"}],"signed":{"_type":"targets","expires":"2027-03-11T01:35:09Z","spec_version":"1.0.31","targets":{"components-113.zip":{"hashes":{"sha256":"8fa9bc61c6367ab5d88d4a227b2a9c75e1ee2832727213b0a29a295d894894b8"},"length":291471287},"components-linux-x86_64-113.zip":{"hashes":{"sha256":"75cbb87ea03181c9fcec0e4fc70befdea9f6b333b018fe99710097ed3f770747"},"length":238221669},"components-linux-x86_64.json":{"hashes":{"sha256":"7dfc28fd315f5e7c17262145a9dee226d998dc7ed0bacc1779604406f9a00044"},"length":49323},"components.json":{"hashes":{"sha256":"d013a5dd100a9267bf349f6bb09714f3b02a7d25c3a486f5da168acecf0d4285"},"length":73468}},"version":113}}',
    },
}

class Offline(FetcherInterface):
    def __init__(self):
        self.sequence = 112
        self.requests = []

    def _fetch(self, url):
        self.requests.append(url)
        if url.startswith(META):
            key = url[len(META):]
            if key in DOCUMENTS[self.sequence]:
                yield DOCUMENTS[self.sequence][key]
                return
        if url.startswith(TARGETS):
            # Neither a later catalogue nor a self-issued release can stand in for
            # this missing file. The signed target must reject a truncated reply.
            yield b""
            return
        raise DownloadHTTPError("Not in the offline fixture", 404)


def check(work, transport, instant, *, captured=None):
    # Replay at a specified historical UTC instant. This changes neither the
    # machine clock nor the signature, version or expiration rules of python-tuf.
    class At(datetime):
        @classmethod
        def now(cls, tz=None):
            return instant.astimezone(tz)

    bootstrap = cli.REPOSITORIES["testnet"]
    if bootstrap["root_sha256"] != ROOT_SHA:
        raise AssertionError("This historical replay needs the original signed public root")
    repo = dict(bootstrap, genesis_hash=GENESIS, compatibility_set="pgn.gold-testnet.v1",
                metadata_url=META, targets_url=TARGETS)
    context = dict(schema="PGN_COMPONENT_STAGE_CONTEXT_V1", network="testnet",
                   platform="linux-x86_64", genesis_hash=GENESIS, compatibility_set=repo["compatibility_set"],
                   minimum_sequence=1, installed=[], protected_roots=[str(work / "PGN-Horizon"), str(work / "data")])
    request = dict(schema="PGN_UPDATE_REQUEST_V1", action="check", selected=["ui", "core", "gpu", "cpu"],
                   context=context, cache=str(work / "cache"))
    with patch.object(trusted_metadata_set, "datetime", SimpleNamespace(datetime=At, timezone=timezone)):
        return cli.run(request if captured is None else captured, repositories={"testnet": repo}, fetcher=transport)


class C18(unittest.TestCase):
    def test_linux_check_follows_112_then_113_and_rejects_missing_catalogue(self):
        with tempfile.TemporaryDirectory() as tmp:
            work, transport = Path(tmp), Offline()
            for sequence in (112, 113):
                transport.sequence = sequence
                transport.requests.clear()
                with self.subTest(sequence=sequence):
                    with self.assertRaises(LengthOrHashMismatchError):
                        check(work, transport, datetime(2026, 12, 11, 2, tzinfo=timezone.utc))
                    targets = [url for url in transport.requests if url.startswith(TARGETS)]
                    self.assertEqual(targets, [TARGETS + CATALOG[sequence] + ".components-linux-x86_64.json"])
                    self.assertIn(META + str(sequence) + ".targets.json", transport.requests)
                    self.assertFalse(any(url.endswith(".zip") for url in transport.requests))

    def test_expired_113_timestamp_cannot_start_a_catalogue_transfer(self):
        with tempfile.TemporaryDirectory() as tmp:
            transport = Offline()
            transport.sequence = 113
            with self.assertRaises(ExpiredMetadataError):
                check(Path(tmp), transport, datetime(2026, 12, 26, tzinfo=timezone.utc))
            self.assertFalse(any(url.startswith(TARGETS) for url in transport.requests))


if __name__ == "__main__":
    unittest.main(verbosity=2)
