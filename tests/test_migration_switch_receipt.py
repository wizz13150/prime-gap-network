"""D39. Stop after the actual renames or profile commit, before the final receipt."""
import json
import subprocess
import tempfile
import unittest
from pathlib import Path

from incident_native import build
import test_incident_20261212_D39 as fixture


BOUNDARIES = r'''
struct StopDir : QDir {
    using QDir::QDir;
    bool rename(const QString& from, const QString& to) {
        if (fault == "fail-chain" && from.endsWith(".migrating") && to.contains("/chain/"))
            return false;
        const bool ok = QDir::rename(from, to);
        if (ok && from.endsWith(".migrating") &&
            ((fault == "after-data" && to.contains("/data/")) ||
             (fault == "after-chain" && to.contains("/chain/")) ||
             (fault == "after-wallet" && to.contains("/wallet/")))) std::_Exit(39);
        return ok;
    }
};
struct StopSave : QSaveFile {
    using QSaveFile::QSaveFile;
    using QSaveFile::write;
    bool switched = false;
    qint64 write(const QByteArray& buffer) {
        switched = QJsonDocument::fromJson(buffer).object()["state"] == "switched";
        return QSaveFile::write(buffer);
    }
    bool commit() {
        const auto path = QDir::fromNativeSeparators(fileName());
        if (fault == "fail-final" && switched && path.contains("/migration/")) return false;
        const bool ok = QSaveFile::commit();
        if (ok && fault == "after-profile" && path.endsWith("/wallet-core.json")) std::_Exit(39);
        return ok;
    }
};
#define QDir StopDir
#define QSaveFile StopSave
'''


class InterruptedSwitch(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        cls.folder = Path(temp.name).resolve()
        source = cls.folder / "bascule.cpp"
        probe = fixture.PROBE.replace("#define QStorageInfo", BOUNDARIES + "\n#define QStorageInfo")
        probe = probe.replace("#undef QFile", "#undef QDir\n#undef QSaveFile\n#undef QFile")
        source.write_text(probe, encoding="utf-8")
        cls.exe, cls.env = build(source, cls.folder)

    def setUp(self):
        c = self.case = fixture.Migration()
        c.folder, c.exe, c.env = self.folder, self.exe, self.env
        self.addCleanup(c.doCleanups)
        c.setUp()

    def interrupt(self, boundary):
        c = self.case
        if boundary.startswith("fail-"):
            self.assertEqual(c.run_migration(boundary)["state"], "failed")
        else:
            result = subprocess.run([self.exe, boundary, str(fixture.MARGIN + 4 * c.payload)],
                                    cwd=c.root, env=dict(self.env, TMP=str(c.root), TEMP=str(c.root),
                                    TMPDIR=str(c.root), PGN_HORIZON_HOME=str(c.home)),
                                    capture_output=True, timeout=30)
            self.assertEqual(result.returncode, fixture.CRASH, result.stderr[-700:])
        self.assertEqual(c.before, fixture.manifest(c.old))
        self.assertTrue(c.target.is_dir())
        self.assertEqual(c.chain.exists(), boundary not in ("after-data", "fail-chain"))
        self.assertEqual(c.wallet.exists(), boundary not in ("after-data", "fail-chain", "after-chain"))
        self.assertEqual(c.profile.exists(), boundary in ("after-profile", "fail-final"))
        self.assertNotEqual(json.loads(c.journal.read_bytes())["state"], "switched")

    def progress(self):
        c = self.case
        fixture.write(c.target / "runtime/count", b"later-generation")
        fixture.write(c.target / "runtime/new-ticket", b"new-state")
        if c.chain.is_dir():
            fixture.write(c.chain / "testnet/blocks/blk00001.dat", b"new-block")
        if c.wallet.is_dir():
            fixture.write(c.wallet / "new-entry", b"inert-new-entry")

    def replay(self, boundary, recover=False):
        c = self.case
        observed = fixture.manifest(c.home)
        result = c.run_migration(free=fixture.MARGIN + 4 * c.payload)
        actual = fixture.manifest(c.home)
        changed = sorted(name for name in set(observed) | set(actual) if observed.get(name) != actual.get(name))
        receipt = c.journal.relative_to(c.home).as_posix()
        print(json.dumps({"cut": boundary, "result": result["state"], "copied": result["copied"],
                          "redirect": result["redirect"], "changed": len(changed),
                          "new_ticket": (c.target / "runtime/new-ticket").is_file(),
                          "aside": len(list(c.home.rglob("*.before-migration-*"))),
                          "profile_on_new_chain": c.profile.is_file() and
                          json.loads(c.profile.read_bytes()).get("data_directory") == c.chain.as_posix()}),
              flush=True)
        self.assertEqual(changed, [receipt] if recover else [], boundary)
        self.assertEqual(result["copied"], 0)
        self.assertTrue((c.target / "runtime/new-ticket").is_file())
        self.assertEqual(result["state"], "switched" if recover else "deferred")
        self.assertEqual(result["redirect"], recover)
        if recover:
            self.assertEqual(json.loads(c.journal.read_bytes())["state"], "switched")
            self.assertEqual(json.loads(c.profile.read_bytes())["data_directory"], c.chain.as_posix())
            self.assertEqual(c.run_migration(free=0)["state"], "already_switched")
            self.assertEqual(actual, fixture.manifest(c.home))

    def test_data_rename(self):
        self.interrupt("after-data")
        self.progress()
        self.replay("after-data")

    def test_chain_rename(self):
        self.interrupt("after-chain")
        self.progress()
        self.replay("after-chain")

    def test_wallet_rename(self):
        self.interrupt("after-wallet")
        self.progress()
        self.replay("after-wallet")

    def test_profile_committed(self):
        self.interrupt("after-profile")
        self.progress()
        self.replay("after-profile", recover=True)

    def test_receipt_write_error(self):
        self.interrupt("fail-final")
        self.progress()
        self.replay("fail-final", recover=True)

    def test_chain_rename_error(self):
        self.interrupt("fail-chain")
        self.progress()
        self.replay("fail-chain")

    def test_later_profile_revision(self):
        self.interrupt("after-profile")
        self.progress()
        profile = json.loads(self.case.profile.read_bytes())
        profile["wallet"] = "later-chosen-identity"
        fixture.write(self.case.profile, json.dumps(profile).encode())
        self.replay("changed-profile")

    def test_legacy_copying_receipt_with_final_names(self):
        self.interrupt("after-profile")
        self.progress()
        c = self.case
        receipt = {"schema": "pgn-horizon-migration-1", "genesis_hash": fixture.GENESIS,
                   "old_copies_kept": True, "state": "copying", "chain": "test"}
        fixture.write(c.journal, json.dumps(receipt).encode())
        self.replay("legacy-copying")

    def test_existing_unreadable_receipt_preserves_new_progress(self):
        self.interrupt("after-profile")
        self.progress()
        fixture.write(self.case.journal, b'{"state":"copying",')
        self.replay("incomplete-json")

    def test_profile_launch_in_progress(self):
        self.interrupt("after-profile")
        self.progress()
        fixture.write(self.case.profile.parent / "wallet-launch-intent.json", b"{}")
        self.replay("busy-profile")

    def test_missing_path_bindings(self):
        self.interrupt("after-profile")
        self.progress()
        receipt = json.loads(self.case.journal.read_bytes())
        receipt.pop("staging", None)
        fixture.write(self.case.journal, json.dumps(receipt).encode())
        self.replay("unbound-receipt")


if __name__ == "__main__":
    unittest.main()
