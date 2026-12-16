"""Daily freshness renewal between releases, checked by reference python-tuf clients.

Throwaway publisher keys only: initialize_keys() creates fresh DPAPI-protected
role keys in a temporary directory, exactly like test_update_publisher.py.
No production key, no network (local fetcher, local bare git remote), no GPU.
"""
from datetime import datetime,timedelta,timezone
from pathlib import Path
import argparse,json,os,shutil,subprocess,sys,unittest
P=Path(__file__).resolve().parents[1];sys.path[:0]=[str(P/'tests'),str(P/'tools'),str(P/'src/update')]
import publish_update_metadata as publisher
import refresh_update_freshness as refresh
import run_daily_freshness as runner
import stage_component_bundle as stage
from horizon_update_client import AuthenticatedUpdates,digest
from test_authenticated_updates import Transport
import test_component_install as fixtures
from tuf.api.exceptions import BadVersionNumberError
from unittest.mock import patch
from securesystemslib.signer import CryptoSigner
from tuf.api.metadata import Metadata, MetaFile, Root, Snapshot, Targets, Timestamp
from tuf.api.serialization.json import JSONSerializer
from tuf.ngclient import Updater

META='https://updates.invalid/metadata/';TARGETS='https://updates.invalid/targets/'
DAY=timedelta(days=1)


@unittest.skipUnless(os.name=='nt','Windows publisher DPAPI')
class FreshnessTests(unittest.TestCase):
    def setUp(self):
        self.fixture=fixtures.InstallTests();self.fixture.setUp();self.root=self.fixture.root
        self.keys=self.root/'publisher-private';self.bootstrap=publisher.initialize_keys(self.keys,'testnet','5'*64)
        self.archive=self.root/'update.zip'
        self.receipt=dict(manifest=self.fixture.manifest,bytes=self.archive.stat().st_size,archive_sha256=digest(self.archive.read_bytes()))
        self.live=self.root/'channel/metadata';self.live.mkdir(parents=True)
        self.transport=Transport();self.start=datetime.now(timezone.utc).replace(microsecond=0)

    def tearDown(self):self.fixture.tearDown()

    # -- channel helpers -------------------------------------------------------
    def serve(self):
        for file in self.live.iterdir():self.transport.files[META+file.name]=file.read_bytes()

    def release(self,version,now=None,*,live=True):
        output=self.root/('release-'+str(version)+'-'+str(len(list(self.root.glob('release-*')))))
        current=self.live if live and (self.live/'timestamp.json').exists() else None
        result=publisher.publish(self.keys,self.archive,self.receipt,output,version,now,live_metadata=current)
        for file in (output/'metadata').iterdir():(self.live/file.name).write_bytes(file.read_bytes())  # as publier.py commits them
        for file in (output/'targets').iterdir():self.transport.files[TARGETS+file.name]=file.read_bytes()
        self.serve();return result

    def renew(self,now,**kwargs):
        receipt=refresh.refresh(self.live,self.keys,now,**kwargs);self.serve();return receipt

    def version(self,role):return Metadata.from_file(str(self.live/(role+'.json'))).signed.version

    # -- clients ---------------------------------------------------------------
    def tuf_client(self,name):
        cache=self.root/'clients'/name
        if not cache.exists():cache.mkdir(parents=True);(cache/'root.json').write_bytes(self.bootstrap)
        updater=Updater(str(cache),META,str(self.root/'downloads'/name),TARGETS,fetcher=self.transport,bootstrap=None)
        updater.refresh();self.assertIsNotNone(updater.get_targetinfo('components.json'))
        return {role:Metadata.from_file(str(cache/(role+'.json'))).signed.version for role in ('timestamp','snapshot','targets')}

    def horizon_client(self,name):
        client=AuthenticatedUpdates(self.root/'horizon'/name,self.bootstrap,digest(self.bootstrap),META,TARGETS,
                                    self.fixture.context,self.fixture.context_sha,fetcher=self.transport)
        self.assertTrue(client.refresh(['cpu'])['publisher_authenticated'])

    def assert_trusted(self,name,timestamp,snapshot,targets):
        self.assertEqual(self.tuf_client(name),dict(timestamp=timestamp,snapshot=snapshot,targets=targets))
        self.horizon_client(name)

    def private_state(self):
        return {path.name:(path.read_bytes(),path.stat().st_mtime_ns)for path in self.keys.iterdir()}

    # -- tests -----------------------------------------------------------------
    def test_release_five_daily_refreshes_release_accepted_at_every_step_and_replay_rejected(self):
        self.assertEqual(self.release(88)['role_versions'],dict(targets=88,snapshot=88,timestamp=88))
        self.assert_trusted('steady',88,88,88);self.tuf_client('offline-since-88')
        replay={}
        for day in range(1,6):
            receipt=self.renew(self.start+day*DAY)
            self.assertEqual(receipt['written'],['timestamp.json']);self.assertFalse(receipt['snapshot']['resigned'])
            replay[88+day]=(self.live/'timestamp.json').read_bytes()
            self.assert_trusted('steady',88+day,88,88)
        self.assertEqual(self.version('timestamp'),93)
        result=self.release(89,self.start+6*DAY)
        self.assertEqual(result['role_versions'],dict(targets=89,snapshot=89,timestamp=94))
        self.assertTrue((self.live/'89.snapshot.json').is_file()and(self.live/'89.targets.json').is_file())
        self.assert_trusted('steady',94,89,89)
        self.assertEqual(self.tuf_client('offline-since-88'),dict(timestamp=94,snapshot=89,targets=89))
        current=self.transport.files[META+'timestamp.json']
        for old in (replay[90],replay[93]):
            self.transport.files[META+'timestamp.json']=old
            with self.assertRaises(BadVersionNumberError):self.tuf_client('steady')
        self.transport.files[META+'timestamp.json']=current
        self.assert_trusted('steady',94,89,89)

    def test_release_signed_only_at_the_sequence_would_be_rejected_after_refreshes(self):
        # Regression proof for the release-side change: the old behaviour
        # (every role = release sequence) is a rollback for trusting clients.
        self.release(88);self.tuf_client('steady')
        for day in range(1,6):self.renew(self.start+day*DAY);self.tuf_client('steady')
        self.release(89,self.start+6*DAY,live=False)
        self.assertEqual(self.version('timestamp'),89)
        with self.assertRaises(BadVersionNumberError):self.tuf_client('steady')

    def test_snapshot_resigned_only_under_ten_days_then_next_release_stays_above(self):
        self.release(88);self.tuf_client('steady')
        receipt=self.renew(self.start+19*DAY)  # snapshot has 11 days left
        self.assertFalse(receipt['snapshot']['resigned']);self.assertEqual(self.version('snapshot'),88)
        before=(self.live/'targets.json').read_bytes(),(self.live/'root.json').read_bytes()
        receipt=self.renew(self.start+21*DAY)  # 9 days left
        self.assertTrue(receipt['snapshot']['resigned'])
        self.assertEqual(receipt['written'],['89.snapshot.json','snapshot.json','timestamp.json'])
        self.assertEqual((self.live/'89.snapshot.json').read_bytes(),(self.live/'snapshot.json').read_bytes())
        self.assertEqual(((self.live/'targets.json').read_bytes(),(self.live/'root.json').read_bytes()),before)
        snapshot=Metadata.from_file(str(self.live/'snapshot.json')).signed
        self.assertEqual(snapshot.expires,self.start+51*DAY);self.assertEqual(snapshot.meta['targets.json'].version,88)
        timestamp=Metadata.from_file(str(self.live/'timestamp.json')).signed
        self.assertEqual((timestamp.version,timestamp.snapshot_meta.version,timestamp.expires),(90,89,self.start+35*DAY))
        self.assertEqual(self.tuf_client('steady'),dict(timestamp=90,snapshot=89,targets=88));self.horizon_client('steady')
        result=self.release(89,self.start+22*DAY)
        self.assertEqual(result['role_versions'],dict(targets=89,snapshot=90,timestamp=91))
        self.assertTrue((self.live/'90.snapshot.json').is_file())
        self.assert_trusted('steady',91,90,89)

    def test_refresh_refuses_when_targets_expire_within_seven_days_and_writes_nothing(self):
        self.release(88);before={file.name:file.read_bytes()for file in self.live.iterdir()}
        with self.assertRaisesRegex(refresh.RefreshRefused,'targets.json v88 expires .*publish a real release'):
            self.renew(self.start+84*DAY)
        self.assertEqual({file.name:file.read_bytes()for file in self.live.iterdir()},before)
        receipt=self.renew(self.start+82*DAY)  # 8 days left: still renewable; expired snapshot re-signed
        self.assertTrue(receipt['snapshot']['resigned']);self.assertEqual(receipt['timestamp']['version'],89)

    def test_refresh_repairs_an_already_expired_timestamp(self):
        self.release(88)
        receipt=self.renew(self.start+20*DAY)  # the v88 timestamp expired six days ago
        self.assertEqual(receipt['timestamp']['version'],89)
        self.assertEqual(self.tuf_client('late'),dict(timestamp=89,snapshot=88,targets=88))

    def test_refresh_never_touches_release_reservation_or_lock(self):
        self.release(88);state=self.private_state()
        reservation=json.loads((self.keys/'publication-state.json').read_bytes())
        self.assertEqual(reservation['schema'],'PGN_PUBLISHER_SEQUENCE_V1')
        with stage.owned_lock(self.keys):  # a release holding the lock does not block a refresh
            receipt=self.renew(self.start+DAY)
        self.assertFalse(receipt['release_reservation_touched']);self.assertEqual(self.private_state(),state)
        self.assertEqual(self.release(89,self.start+2*DAY)['role_versions'],dict(targets=89,snapshot=89,timestamp=90))

    def test_dry_run_and_tampered_live_metadata_write_nothing(self):
        self.release(88);before={file.name:file.read_bytes()for file in self.live.iterdir()}
        receipt=self.renew(self.start+DAY,dry_run=True)
        self.assertEqual((receipt['written'],receipt['timestamp']['version']),([],89))
        self.assertEqual({file.name:file.read_bytes()for file in self.live.iterdir()},before)
        tampered=json.loads(before['timestamp.json']);tampered['signed']['expires']='2099-01-01T00:00:00Z'
        (self.live/'timestamp.json').write_text(json.dumps(tampered))
        with self.assertRaises(Exception)as caught:self.renew(self.start+DAY)
        self.assertNotIsInstance(caught.exception,refresh.RefreshRefused)
        self.assertEqual((self.live/'timestamp.json').read_text(),json.dumps(tampered))

    def test_runner_commits_only_metadata_and_pushes_with_lease_to_a_local_remote(self):
        self.release(88)
        channel='updates/gold-testnet-test/metadata';work=self.root/'work';origin=self.root/'origin.git'
        def git(repo,*args):
            return subprocess.run(['git','-C',str(repo),'-c','user.name=Test','-c','user.email=test@pgn.invalid',*args],
                                  check=True,stdout=subprocess.PIPE,stderr=subprocess.PIPE).stdout.decode().strip()
        work.mkdir();git(work,'init','-q','-b','main');(work/channel).mkdir(parents=True)
        for file in self.live.iterdir():shutil.copyfile(file,work/channel/file.name)
        (work/'README.md').write_text('unrelated');git(work,'add','-A');git(work,'commit','-q','-m','release 88')
        git(self.root,'clone','-q','--bare',str(work),str(origin));git(work,'remote','add','origin',str(origin))
        (work/'README.md').write_text('local edit must survive')
        head=git(work,'rev-parse','HEAD');log=self.root/'freshness.log'
        args=runner.parser().parse_args(['--repo',str(work),'--keys',str(self.keys),'--log',str(log),'--channel',channel])
        self.assertEqual(runner.run(args,runner.Log(log),self.start+10*60*timedelta(seconds=1)),0)  # just released: skip
        self.assertEqual(git(origin,'rev-parse','main'),head)
        self.assertEqual(runner.run(args,runner.Log(log),self.start+DAY),0)
        pushed=git(origin,'rev-parse','main');self.assertNotEqual(pushed,head)
        self.assertEqual(git(origin,'rev-parse',pushed+'^'),head)
        self.assertEqual(git(origin,'diff-tree','-r','--name-only','--no-commit-id',head,pushed).splitlines(),[channel+'/timestamp.json'])
        served=Metadata.from_bytes(subprocess.run(['git','-C',str(origin),'cat-file','blob',pushed+':'+channel+'/timestamp.json'],
                                                  check=True,stdout=subprocess.PIPE).stdout).signed
        self.assertEqual(served.version,89)
        self.assertEqual((git(work,'rev-parse','HEAD'),(work/'README.md').read_text()),(head,'local edit must survive'))
        self.assertEqual(runner.run(args,runner.Log(log),self.start+DAY+DAY/2),0)  # renewed 12 h ago: skip
        self.assertEqual(git(origin,'rev-parse','main'),pushed)
        pause=self.root/'PAUSE';pause.write_text('release')
        args.pause_file=str(pause);self.assertEqual(runner.run(args,runner.Log(log),self.start+3*DAY),0)
        self.assertEqual(git(origin,'rev-parse','main'),pushed)
        text=log.read_text(encoding='utf-8')
        for expected in ('skip: timestamp renewed','pushed '+pushed[:12],'PAUSE:'):self.assertIn(expected,text)


class DailyDeadlines(unittest.TestCase):
    now = datetime(2026, 12, 16, 21, tzinfo=timezone.utc)

    def setUp(self):
        self.roles = {r: CryptoSigner.generate_ed25519() for r in ("root", "targets", "snapshot", "timestamp")}
        self.args = ["--repo", "fixture", "--keys", "unused", "--dry-run"]

    def channel(self, root_days=365, targets_days=90, age=12):
        def signed(role):
            document = Metadata(role)
            document.sign(self.roles[role.type])
            return document.to_bytes(JSONSerializer(compact=True))

        root = Root(expires=self.now + timedelta(days=root_days), consistent_snapshot=True)
        for name, signer in self.roles.items():
            root.add_key(signer.public_key, name)
        targets = signed(Targets(version=88, expires=self.now + timedelta(days=targets_days)))
        snapshot = Snapshot(version=90, expires=self.now + timedelta(days=20))
        snapshot.meta["targets.json"] = MetaFile.from_data(88, targets, ["sha256"])
        snapshot = signed(snapshot)
        timestamp = Timestamp(version=170, expires=self.now + timedelta(days=14, hours=-age))
        timestamp.snapshot_meta = MetaFile.from_data(90, snapshot, ["sha256"])
        self.files = {"root.json": signed(root), "targets.json": targets, "88.targets.json": targets,
                      "90.snapshot.json": snapshot, "snapshot.json": snapshot, "timestamp.json": signed(timestamp)}

    def git(self, repo, verb, *params):
        if verb == "fetch":
            return b""
        if verb == "rev-parse":
            return b"1" * 40
        if verb == "ls-tree":
            return b"".join((runner.CHANNEL + "/" + name).encode() + b"\0" for name in self.files)
        self.assertEqual(verb, "cat-file")
        return self.files[params[-1].rsplit("/", 1)[1]]

    def check(self, code, message, renew=False):
        log = []
        with (patch.object(runner, "git", self.git),
              patch.object(runner, "Log", return_value=log.append),
              patch.object(runner, "datetime") as clock,
              patch.object(refresh, "publisher_signer", return_value=(
                  Path("unused").resolve(), self.roles.__getitem__)) as signer,
              patch.object(refresh, "_write", side_effect=AssertionError("dry run wrote metadata"))):
            clock.now.return_value = self.now
            actual = runner.main(self.args)
        self.assertEqual(actual, code, log)
        self.assertIn(message, log[-1])
        self.assertEqual(signer.call_count, int(renew))

    def test_root_crosses_minimum_between_daily_checks(self):
        self.channel(root_days=6.75)
        self.check(2, "root.json expires")

    def test_targets_cross_minimum_between_daily_checks(self):
        self.channel(targets_days=6.75)
        self.check(2, "targets.json v88 expires")

    def test_exactly_seven_days_and_recent_timestamp_still_skip(self):
        self.channel(root_days=7, targets_days=7)
        self.check(0, "skip: timestamp renewed")

    def test_new_release_immediately_followed_by_a_check(self):
        self.channel(age=0)
        self.check(0, "skip: timestamp renewed")

    def test_due_healthy_refresh_dry_run(self):
        self.channel(age=24)
        self.check(0, "timestamp v171", renew=True)

    def test_due_refresh_already_refused(self):
        self.channel(targets_days=6.75, age=24)
        self.check(2, "targets.json v88 expires")


if __name__=='__main__':unittest.main()
