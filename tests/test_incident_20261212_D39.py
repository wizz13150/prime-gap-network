"""D39. First-launch profile migration on tiny synthetic trees and simulated disk space."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

from incident_native import build

GENESIS = "d" * 64
WALLET = "synthetic-identity"
MIB = 1 << 20
MARGIN = 512 * MIB
CRASH = 39

PROBE = r'''
#include <QtCore/QtCore>
#include <cstdlib>
#include <iostream>
#include "app/horizon_home.h"

static QString fault;
static qint64 budget;
static qint64 copied;

// Only the free-space answer is simulated. Never query real free space.
struct SimulatedVolume {
    explicit SimulatedVolume(const QString& path) {
        if (path != QDir::current().filePath("home")) std::_Exit(91);
    }
    bool isValid() const { return true; }
    qint64 bytesAvailable() const {
        qint64 occupied = 0;
        QDirIterator entries(QDir::current().filePath("home"), QDir::Files, QDirIterator::Subdirectories);
        while (entries.hasNext()) {
            const auto file = entries.next();
            if (file.contains(".migrating/")) occupied += entries.fileInfo().size();
        }
        return budget - occupied;
    }
};

// Leave a genuine partial staging file by stopping only this test process.
struct FaultFile : QFile {
    using QFile::QFile;
    using QFile::write;
    qint64 write(const QByteArray& buffer) {
        const auto path = QDir::fromNativeSeparators(fileName());
        if (!path.startsWith(QDir::current().filePath("home/"))) std::_Exit(92);
        if (!path.contains(".migrating/")) return QFile::write(buffer);
        copied += buffer.size();
        if (path.endsWith("/blocks/blk00000.dat")) {
            if (fault == "corrupt") {
                auto different = buffer;
                different[0] = '!';
                return QFile::write(different);
            }
            if (fault == "interrupt") {
                if (QFile::write(buffer) != buffer.size() || !flush()) std::_Exit(93);
                std::_Exit(39);
            }
        }
        return QFile::write(buffer);
    }
};

#define QStorageInfo SimulatedVolume
#define QFile FaultFile
#include "app/horizon_migration.h"
#undef QFile
#undef QStorageInfo

int main(int argc, char** argv) {
    if (argc != 3) return 94;
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName("D39");
    const auto here = QDir::current();
    if (here.canonicalPath().isEmpty() || here.dirName().isEmpty()
        || !here.dirName().startsWith("synthetic-")
        || QDir(here.filePath("..")).canonicalPath() != QDir(QCoreApplication::applicationDirPath()).canonicalPath())
        return 95;
    const auto home = here.filePath("home");
    qputenv("PGN_HORIZON_HOME", home.toUtf8());
    using namespace pgn::app;
    if (horizonHome() != home || !QFileInfo::exists(here.filePath("Temp/profile/wallet-core.json"))) return 96;
    fault = QString::fromLatin1(argv[1]);
    budget = QByteArray(argv[2]).toLongLong();
    const QString genesis(64, 'd');
    HorizonMigrationRequest r;
    r.genesis = genesis;
    r.oldDataRoot = here.filePath("Temp/data");
    r.newDataRoot = horizonStateRoot() + "/data/" + genesis;
    r.oldProfileDir = here.filePath("Temp/profile");
    if (fault == "data-only") r.oldProfileDir.clear();
    r.newProfileDir = horizonCoreProfileDirectory(genesis, true);
    r.chainTarget = horizonChainDirectory(genesis);
    r.walletTarget = horizonWalletDirectory(genesis);
    r.journal = horizonStateRoot() + "/migration/" + genesis + ".json";
    r.stamp = "fixture";
    const auto out = runHorizonMigration(r);
    const QJsonObject answer{
        {"state", migrationStateName(out.state)}, {"reason", out.message},
        {"redirect", migratedFromDataRoot(r.journal, genesis, r.oldDataRoot)},
        {"copied", copied}, {"margin", r.marginBytes}
    };
    std::cout << QJsonDocument(answer).toJson(QJsonDocument::Compact).toStdString() << std::endl;
}
'''


def write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def digest(data):
    return hashlib.sha256(data).digest()


def manifest(tree):
    return {p.relative_to(tree).as_posix(): (digest(p.read_bytes()), p.stat().st_mtime_ns)
            for p in tree.rglob("*") if p.is_file()}


def receipt_hash(entries):
    return hashlib.sha256(b"".join(k.encode() + b"\0" + str(len(v)).encode() + b"\0" + digest(v)
                                  for k, v in sorted(entries.items()))).hexdigest()


class Migration(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        cls.folder = Path(temp.name).resolve()
        source = cls.folder / "d39.cpp"
        source.write_text(PROBE, encoding="utf-8")
        cls.exe, cls.env = build(source, cls.folder)

    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="synthetic-", dir=self.folder)
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.old = self.root / "Temp"
        self.home = self.root / "home"
        self.home.mkdir()
        self.target = self.home / "D39/data" / GENESIS
        self.chain = self.home / "chain" / GENESIS[:16]
        self.wallet = self.home / "wallet" / GENESIS[:16]
        self.profile = self.home / "D39/node/testnet" / GENESIS / "wallet-core.json"
        self.journal = self.home / "D39/migration" / (GENESIS + ".json")
        self.block = "testnet/blocks/blk00000.dat"
        self.script = "testnet/ui-runtime/worker-stream.json"
        self.data = {"runtime/count": b"observed-profile",
                     "runtime/active-journal": b"pending-job",
                     "social/selection.ini": b"profile=synthetic-identity\n",
                     self.script: json.dumps({"state": (self.old / "data/runtime").as_posix()}).encode()}
        self.blocks = {self.block: b"x" * (MIB + 731),
                       "testnet/chainstate/000001.ldb": b"mock-height-and-identity"}
        self.keys = {WALLET + "/wallet.dat": b"INERT NON-WALLET BYTES",
                     WALLET + "/wallet.dat-journal": b""}
        for source, entries in [(self.old / "data", self.data), (self.old / "chain", self.blocks),
                                (self.old / "chain/testnet/wallets", self.keys)]:
            for relative, content in entries.items():
                write(source / relative, content)
        (self.old / "data/diagnostics/flight").mkdir(parents=True)
        self.identity = {"schema": "pgn-core-deployment-3", "chain": "test", "genesis_hash": GENESIS,
                         "wallet": WALLET, "create_wallet": False,
                         "data_directory": (self.old / "chain").as_posix(),
                         "approved_data_directory": (self.old / "chain").as_posix()}
        write(self.old / "profile/wallet-core.json", json.dumps(self.identity).encode())
        self.before = manifest(self.old)
        self.payload = sum(len(v) for group in (self.data, self.blocks, self.keys) for v in group.values())

    def run_migration(self, fault="normal", free=None):
        available = self.payload + MARGIN if free is None else free
        env = dict(self.env, TMP=str(self.root), TEMP=str(self.root), TMPDIR=str(self.root),
                   PGN_HORIZON_HOME=str(self.home))
        command = [self.exe, fault, str(available)]
        result = subprocess.run(command, cwd=self.root, env=env, capture_output=True, timeout=30)
        self.assertEqual(self.before, manifest(self.old), "source bytes or timestamps changed")
        self.assertTrue((self.old / "data/diagnostics/flight").is_dir())
        if fault == "interrupt":
            self.assertEqual(result.returncode, CRASH, result.stderr[-700:])
            return
        self.assertEqual(result.returncode, 0, result.stderr[-700:])
        answer = json.loads(result.stdout)
        self.assertEqual(answer["margin"], MARGIN)
        return answer

    def assert_switched(self, answer):
        self.assertEqual(answer["state"], "switched", answer)
        self.assertTrue(answer["redirect"])
        journal = json.loads(self.journal.read_bytes())
        self.assertEqual(journal["state"], "switched")
        self.assertEqual(journal["genesis_hash"], GENESIS)
        self.assertTrue(journal["old_copies_kept"])
        for group, files, dest in [("data", self.data, self.target), ("chain", self.blocks, self.chain),
                                   ("wallets", self.keys, self.wallet)]:
            info = journal[group]
            self.assertEqual(info["manifest_sha256"], receipt_hash(files))
            self.assertEqual(info["files"], len(files))
            self.assertEqual(int(info["bytes"]), sum(map(len, files.values())))
            self.assertEqual(set(manifest(dest)), set(files))
            for name, body in files.items():
                if name == self.script:
                    self.assertEqual(json.loads((dest / name).read_bytes()),
                                     {"state": (self.target / "runtime").as_posix()})
                else:
                    self.assertEqual((dest / name).read_bytes(), body)
        self.assertTrue((self.target / "diagnostics/flight").is_dir())
        self.assertEqual(json.loads(self.profile.read_bytes()),
                         dict(self.identity, data_directory=self.chain.as_posix(),
                              approved_data_directory=self.chain.as_posix(),
                              wallet_directory=self.wallet.as_posix()))
        self.assertFalse(any(self.home.rglob("*.migrating")))

    def interrupted(self):
        self.run_migration("interrupt")
        self.assertEqual(json.loads(self.journal.read_bytes())["state"], "copying")
        self.assertFalse(self.target.exists() or self.chain.exists() or self.profile.exists() or self.wallet.exists())
        part = Path(str(self.chain) + ".migrating") / self.block
        self.assertEqual(part.read_bytes(), self.blocks[self.block][:MIB])
        return sum(f.stat().st_size for stage in self.home.rglob("*.migrating")
                   for f in stage.rglob("*") if f.is_file())

    def test_defers_without_room_or_with_launch_in_progress(self):
        low = self.run_migration(free=MARGIN + self.payload - 1)
        self.assertEqual(low["state"], "deferred")
        self.assertFalse(low["redirect"] or low["copied"] or self.journal.exists())
        self.assertEqual(manifest(self.home), {})
        write(self.old / "profile/wallet-launch-intent.json", b"{}")
        self.before = manifest(self.old)
        held = self.run_migration()
        self.assertEqual(held["state"], "deferred")
        self.assertFalse(held["redirect"] or held["copied"] or self.journal.exists())

    def test_corrupted_output_is_rejected_before_switch(self):
        bad = self.run_migration("corrupt")
        self.assertEqual(bad["state"], "failed")
        self.assertIn("Verification failed", bad["reason"])
        self.assertFalse(bad["redirect"] or self.profile.exists() or self.target.exists()
                         or self.chain.exists() or self.wallet.exists())
        self.assertEqual(json.loads(self.journal.read_bytes())["state"], "failed")
        kept = Path(str(self.chain) + ".migrating.failed-fixture") / self.block
        self.assertEqual(kept.read_bytes()[:1], b"!")
        self.assert_switched(self.run_migration())
        self.assertTrue(kept.is_file())

    def test_interruption_completion_and_no_recopy(self):
        self.interrupted()
        self.assert_switched(self.run_migration(free=MARGIN + 3 * self.payload))
        stable = manifest(self.home)
        again = self.run_migration(free=0)
        self.assertEqual(again["state"], "already_switched")
        self.assertTrue(again["redirect"])
        self.assertEqual(again["copied"], 0)
        self.assertEqual(stable, manifest(self.home))

    def test_later_interruption_keeps_the_earlier_switched_data_active(self):
        first = self.run_migration("data-only")
        self.assertTrue(first["redirect"], first)
        write(self.target / "runtime/new-progress", b"after-the-first-switch")
        stable = manifest(self.target)
        self.run_migration("interrupt")
        saved = json.loads(self.journal.read_bytes())
        self.assertEqual(saved["previous"]["state"], "switched")
        self.assertEqual(saved["state"], "copying")
        result = self.run_migration()
        self.assertEqual(result["state"], "switched", result)
        self.assertTrue(result["redirect"])
        self.assertEqual(stable, manifest(self.target))
        self.assertEqual(json.loads(self.journal.read_bytes())["data"], saved["previous"]["data"])

    def test_restart_when_only_abandoned_copies_consume_the_margin(self):
        # The synthetic volume accounts for payload bytes. Metadata is budgeted separately.
        occupied = self.interrupted()
        self.assertGreaterEqual(occupied, MIB)
        resumed = self.run_migration()
        self.assert_switched(resumed)
        saved = sum(map(len, self.data.values()))
        self.assertEqual(resumed["copied"], self.payload - saved, "completed data staging was copied again")

    def test_partial_cleanup_still_requires_the_full_margin(self):
        self.interrupted()
        low = self.run_migration(free=MARGIN + self.payload - 1)
        self.assertEqual(low["state"], "deferred")
        self.assertFalse(low["redirect"] or low["copied"] or self.profile.exists())
        self.assert_switched(self.run_migration())

    def test_unrelated_staging_is_never_claimed(self):
        unrelated = Path(str(self.chain) + ".migrating") / "live/identity"
        write(unrelated, b"ANOTHER ACTIVE PROFILE")
        result = self.run_migration(free=MARGIN + 2 * self.payload)
        self.assertTrue(unrelated.is_file(), "unowned staging file was deleted")
        self.assertEqual(unrelated.read_bytes(), b"ANOTHER ACTIVE PROFILE")
        self.assertEqual(result["state"], "deferred")
        self.assertFalse(result["redirect"] or result["copied"] or self.journal.exists())

    def test_resume_rechecks_complete_staging_before_reuse(self):
        self.interrupted()
        stale = Path(str(self.target) + ".migrating") / "runtime/count"
        old = stale.read_bytes()
        write(stale, b"?" * len(old))
        stable = manifest(self.home)
        result = self.run_migration(free=MARGIN + 3 * self.payload)
        self.assertEqual(result["state"], "deferred")
        self.assertFalse(result["redirect"] or result["copied"] or self.profile.exists())
        self.assertEqual(stable, manifest(self.home))

    def test_interruption_does_not_authorise_removing_unexpected_files(self):
        self.interrupted()
        stage = Path(str(self.chain) + ".migrating")
        write(stage / "another/identity", b"UNRELATED")
        stable = manifest(self.home)
        result = self.run_migration(free=MARGIN + 3 * self.payload)
        self.assertEqual(result["state"], "deferred")
        self.assertEqual(stable, manifest(self.home))

    def test_changed_partial_file_is_never_reclaimed(self):
        self.interrupted()
        part = Path(str(self.chain) + ".migrating") / self.block
        write(part, b"wrong-prefix")
        stable = manifest(self.home)
        result = self.run_migration(free=MARGIN + 3 * self.payload)
        self.assertEqual(result["state"], "deferred")
        self.assertEqual(stable, manifest(self.home))

    def test_legacy_record_without_staging_paths_cannot_authorise_deletion(self):
        self.interrupted()
        record = json.loads(self.journal.read_bytes())
        record.pop("staging", None)
        write(self.journal, json.dumps(record).encode())
        stable = manifest(self.home)
        result = self.run_migration(free=MARGIN + 3 * self.payload)
        self.assertEqual(result["state"], "deferred")
        self.assertEqual(stable, manifest(self.home))

    def test_interrupted_receipt_must_match_the_active_profile(self):
        self.interrupted()
        record = json.loads(self.journal.read_bytes())
        record["genesis_hash"] = "e" * 64
        write(self.journal, json.dumps(record).encode())
        stable = manifest(self.home)
        result = self.run_migration(free=MARGIN + 3 * self.payload)
        self.assertEqual(result["state"], "deferred")
        self.assertEqual(stable, manifest(self.home))


if __name__ == "__main__":
    unittest.main()
