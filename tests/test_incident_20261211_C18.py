"""C18. Offline Linux check against the actual signed 112 and 113 target lists.

The Linux catalogue and the old installer's files are unavailable. This test
stops at the missing catalogue and must not imply that Qt selected an update,
that the archive was downloaded, or that the original incident was reproduced.
Separately, real Qt selection methods receive the public version vector with
a simulated publisher response and inert local files. Their prepare_install
request crosses the real Python inventory with simulated POSIX owner bits.
No signer, program from a package, installed profile or network is used.
"""
from datetime import datetime, timezone
from hashlib import sha256
import json
import os
import subprocess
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
from build_component_bundle import primary_programs, COMPONENT_PREFIX
from stage_component_bundle import StageError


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


QT_FIXTURE = r"""
#include <QApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDialog>
#include <QMessageBox>
#include <QTimer>
#include <QCloseEvent>
#include <QSemaphore>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMap>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QThread>
#include <QVersionNumber>
#include <QtConcurrent/QtConcurrentRun>
#include <iostream>
#include <optional>
// Keep Qt and the hashing implementation native. Exercise the non-Windows
// branches of the source under test, including the inventory after the click.
#include "update/code_file_digest.h"
#include "catalog_linux.h"
namespace pgn::update {
struct ComponentUpdateDeployment{ QJsonObject context; };
static void require(bool value,const char*){ if(!value) std::abort(); }
static QString updateStateDirectory(const QString&){return QDir::currentPath()+"/state";}
struct TargetKernel { static QString kernelType(){return "linux";} };
#define QSysInfo TargetKernel
@comparison@
@request@
#undef QSysInfo
}
namespace pgn::ui {
@context@
@ids@
@inspect@
QByteArray componentProfileIdentity(const ComponentVersionsContext&ctx){ return ctx.profileIdentity; }
struct Captured {
 QJsonArray rows;
 std::function<void()> launchError;
 bool busy()const{return rows.size()>1&&!launchError;}
 void cancel(){std::abort();}
 bool start(const QJsonObject& value){ rows.append(value);
  if(launchError&&value.value("action").toString()=="prepare_install")launchError();
  return true;}
};
struct ComponentVersionsDialog: public QDialog {
 ComponentVersionsContext context_;
 pgn::update::ComponentUpdateDeployment deployment_;
 QJsonObject localSnapshot_,published_,preparedRequest_;
 QPointer<QFutureWatcher<QJsonObject>> preparationInventory_;
 QByteArray inventoryProfileIdentity_,preparedProfileIdentity_;
 bool busy_{},installStarted_{},localBusy_{},publishedFresh_{},recoveryNeeded_{},closing_{},downloading_{},coreRepairOffered_{};
 Captured recorder;
 Captured* service_=&recorder;
 QTableWidget* components_=new QTableWidget(0,4,this);
 QLabel* status_=new QLabel(this);
 QLabel* localSummary_=new QLabel(this);
 QPushButton* prepare_=new QPushButton(this);
 QPushButton* install_=new QPushButton(this);
 std::function<void(const QJsonObject&)> onLocalSnapshot,onPublishedCatalog;
 bool updateRestartRequired()const{return false;}
 void setBusy(bool v){busy_=v;if(!v)downloading_=false;}
 void setStatus(QString v){status_->setText(v);}
 void updateRecovery(){}
 void fitContentHeight(){}
 void installPrepared(){std::abort();}
 void invalidatePreparedUpdate(){std::abort();}
 void withUpdateService(std::function<void()>){std::abort();}
 void presentUpdateFailure(QString v){setBusy(false);setStatus(v);}
 QStringList selected()const;
 void updateRows();
 void presentLocal(const QJsonObject&);
 void refreshPublished();
 void presentPublished(const QJsonObject&,const QString& status={});
 void prepareSelected();
 QTimer* resultPoll_=new QTimer(this);
 std::function<bool()> confirmKeepDownloading;
 bool keepDownloadInBackground();
 void closeEvent(QCloseEvent*)override;
 void reject()override;
 void startPreparation(const QStringList&);
 QJsonObject request(const QString&,const QStringList&)const;
};
@methods@
}
int main(int argc,char**argv){
 QApplication app(argc,argv);
 using namespace pgn::ui;
 QThreadPool::globalInstance()->setMaxThreadCount(1);
 auto& d=*new ComponentVersionsDialog;
 QPointer<ComponentVersionsDialog> live(&d);
 d.setAttribute(Qt::WA_DeleteOnClose);
 d.show();
 auto& context=d.context_;
 const QString root=QDir::currentPath();
 context.manifestPath=root+"/components.json";context.mutableDataRoot=root+"/data";
 d.deployment_.context={{"network","testnet"},{"genesis_hash","093328ec9407c5dcc8ded42988d83b83e9bb20310c7bb9ede44045299e1ef0d5"},{"abi","pgn.gold-testnet.v1"},{"compatibility_set","pgn.gold-testnet.v1"}};
 const QString scenario=QString::fromLatin1(argv[1]);
 const QStringList version={"1.0.66","1.0.21","1.0.51","1.0.0"};
 const QStringList dirs={"","Core/","EngineRuntime/","EngineRuntime/cpu/"};
 QJsonArray local, remote;
 auto save=[](QString file,QByteArray bytes){
   QFile f(file); if(!f.open(QIODevice::WriteOnly|QIODevice::Truncate)||f.write(bytes)!=bytes.size())std::abort();
   f.close(); if(!f.setPermissions(QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner))std::abort();
 };
 for(int i=0;i<ids.size();++i){
  const auto id=ids[i], prefix=dirs[i], path=prefix+id+".exe";
  QDir().mkpath(root+"/"+prefix);
  context.codeRoots[id]=QFileInfo(root+"/"+prefix).canonicalFilePath();
  const auto program=root+"/"+path;
  context.primaryPrograms[id]=program;
  const QByteArray bytes="inert "+id.toUtf8();
  save(program,bytes);
  const auto sha=QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
  local.append(QJsonObject{{"id",id},{"version",version[i]},{"files",QJsonArray{QJsonObject{{"path",path},{"sha256",sha}}}}});
  remote.append(QJsonObject{{"id",id},{"version",!i&&scenario!="same"?QString("1.0.67"):version[i]}});
 }
 if(scenario!="missing")save(context.manifestPath,QJsonDocument(QJsonObject{{"schema","PGN_COMPONENT_MANIFEST_V1"},{"network","testnet"},{"published",true},{"components",local}}).toJson());
 QObject::connect(d.prepare_,&QPushButton::clicked,&d,[&]{d.prepareSelected();});
 d.presentLocal(inspectResolvedLocalComponentVersions(context,ComponentInventory::Manifest));
 d.refreshPublished();
 d.presentPublished({{"schema","PGN_AUTHENTICATED_COMPONENT_VIEW_V1"},{"publisher_authenticated",true},{"sequence",113},{"components",remote}});
 const auto before=d.selected();auto ready=d.prepare_->isEnabled();
 const bool closing=scenario.startsWith("close")||scenario=="escape";
 if(scenario=="close-start-error")d.recorder.launchError=[&]{d.presentUpdateFailure("Launch failed");};
 int asked=0;
 QSemaphore entered,release;
 d.confirmKeepDownloading=[&]{
  ++asked;
  if(scenario=="close-finished"||scenario=="close-start-error"){
   // File verification or the service launch failed inside the modal question.
   release.release();QThreadPool::globalInstance()->waitForDone();app.processEvents();
   if(d.preparationInventory_)std::abort();
  }
  return scenario!="close-stop";
 };
 if(closing){
  // Hold the only worker just until the close event. No timing assumption on disk I/O.
  QThreadPool::globalInstance()->start([&]{entered.release();release.acquire();});
  entered.acquire();
 }
 if(scenario=="changed"||scenario=="close-changed"||scenario=="close-finished")save(context.primaryPrograms["ui"],"changed");
 if(scenario!="check")d.prepare_->click();
 auto calls=d.recorder.rows;
 if(closing){
  if(!d.preparationInventory_)std::abort();
  if(scenario=="escape")d.reject();else d.close();
  app.sendPostedEvents(nullptr,QEvent::DeferredDelete);
  release.release();
  QThreadPool::globalInstance()->waitForDone();
  app.processEvents();
 }
 QElapsedTimer elapsed;elapsed.start();
 while(live&&d.preparationInventory_&&elapsed.elapsed()<10000){app.processEvents();QThread::msleep(1);}
 if(live&&d.preparationInventory_)return 33;
 if(closing){
  std::cout<<QJsonDocument(QJsonObject{{"asked",asked},{"alive",bool(live)},{"busy",live&&d.busy_},{"downloading",live&&d.downloading_},{"visible",live&&d.isVisible()},
    {"status",live?d.status_->text():QString{}},{"calls",live?d.recorder.rows:calls}}).toJson(QJsonDocument::Compact).constData();
  return 0;
 }
 std::cout<<QJsonDocument(QJsonObject{{"before",QJsonArray::fromStringList(before)},{"enabled",ready},{"after",QJsonArray::fromStringList(d.selected())},{"status",d.status_->text()},{"calls",d.recorder.rows}}).toJson(QJsonDocument::Compact).constData();
}
"""

def source(root,folder):
    """Use production bodies only. The profile, publisher and service endpoint are doubles."""
    def linux(s):
        return s.replace('#ifdef Q_OS_WIN','#if 0').replace('#ifndef Q_OS_WIN','#if 1')
    def part(s,begin,end):
        i=s.index(begin)
        return s[i:s.index(end,i+1)]
    def body(s,begin):
        i=s.index(begin)
        if s[i:s.index('\n',i)].endswith('}'):
            return s[i:s.index('\n',i)]
        return s[i:s.index('\n}',i)+2]
    def get(rel):
        return (root/'src'/rel).read_text(encoding="utf-8")
    (folder/'catalog_linux.h').write_text(linux(get('update/component_catalog.h')),encoding='utf-8')
    ui=get('ui/component_versions_dialog.cpp')
    helper=get('update/component_update_service.cpp')
    header=get('ui/component_versions_dialog.h')
    snippet=QT_FIXTURE
    for label,content in dict(
        comparison=body(helper,'std::optional<int> componentVersionComparison('),
        request=body(helper,'QJsonObject componentUpdateRequest('),
        context=part(header,'struct ComponentVersionsContext {','QJsonObject inspectLocalComponentVersions'),
        ids=part(ui,'const QStringList ids','QString codeDirectory'),
        inspect=body(ui,'static QJsonObject inspectResolvedLocalComponentVersions('),
        methods='\n'.join(body(ui,v+' ComponentVersionsDialog::'+name+'(') for v,name in [
            ('QStringList','selected'),('void','presentLocal'),('void','updateRows'),('QJsonObject','request'),
            ('void','refreshPublished'),('void','presentPublished'),('void','prepareSelected'),('void','startPreparation'),
             ('bool','keepDownloadInBackground'),('void','closeEvent'),('void','reject')])).items():
        snippet=snippet.replace('@'+label+'@',linux(content))
    probe=folder/'c18.cpp'
    probe.write_text(snippet,encoding='utf-8')
    return probe

def run(root,folder):
    import incident_native
    probe=source(root,folder)
    exe,env=incident_native.build(probe,folder,extra=['-lQt6Concurrent'],includes=[root/'src'])
    for scenario in ('check','update','same','missing','changed','close','escape','close-stop','close-changed','close-finished','close-start-error'):
        home=folder/scenario
        home.mkdir(exist_ok=True)
        for key in ('APPDATA','LOCALAPPDATA','HOME','TMP','TEMP','TMPDIR','XDG_RUNTIME_DIR','XDG_CACHE_HOME'):
            env[key]=str(home)
        child=subprocess.run([exe,scenario],env=env,cwd=home,capture_output=True,timeout=30)
        if child.returncode:
            raise RuntimeError((child.returncode,child.stderr[:600]))
        result=json.loads(child.stdout)
        yield scenario, result


PARENT = {"ui": "1.0.66", "core": "1.0.21", "gpu": "1.0.51", "cpu": "1.0.0"}
AT_RELEASE = datetime(2026, 12, 11, 2, tzinfo=timezone.utc)


def prepare(work, request, transport, variant):
    # Rebuild a tiny Linux layout. Windows executable suffixes used by Qt in
    # the projection above cannot represent the Linux file names or mode bits.
    base = work / "parent"
    base.mkdir()
    components = []
    programs = primary_programs("linux-x86_64")
    for item in request["context"]["installed"]:
        name = item["id"]
        path = base / programs[name]
        path.parent.mkdir(exist_ok=True, parents=True)
        body = b"inert " + name.encode()
        path.write_bytes(body)
        path.chmod(0o600 if variant == "permission" and name == "core" else 0o700)
        components.append(dict(item, files=[dict(path=programs[name].removeprefix(COMPONENT_PREFIX[name]),
                                                bytes=len(body), sha256=sha256(body).hexdigest())]))
    manifest = dict(schema="PGN_COMPONENT_MANIFEST_V1", published=True, network="testnet",
                    platform="linux-x86_64", components=components, release_version="91")
    (base / "components.json").write_text(json.dumps(manifest), encoding="utf-8")
    if variant == "extra":
        (base / "local-note.txt").write_text("extra", encoding="utf-8")
    request.update(cache=str(work / "cache"), installation_store=str(work / "installation"),
                   base_cohort=str(base))
    request["context"]["protected_roots"] = [str(base), str(work / "data")]
    stat = Path.stat
    program_set = {base / name for name in programs.values()}

    def mode(path, *args, **kwargs):
        info = stat(path, *args, **kwargs)
        if os.name == "nt" and path in program_set:
            no_exec = variant == "permission" and path == base / programs["core"]
            bits = info.st_mode & ~0o100 if no_exec else info.st_mode | 0o100
            return SimpleNamespace(**{k: getattr(info, k) for k in dir(info)
                                      if k.startswith("st_") and k != "st_mode"}, st_mode=bits)
        return info

    with patch.object(Path, "stat", mode):
        return check(work, transport, AT_RELEASE, captured=request)


class C18Selection(unittest.TestCase):
    def test_linux_selection_to_real_cli_before_archive(self):
        # The 112->113 recipe changes only UI. No Qt signal starts a
        # download during 'check'. A simulated click must recheck the files.
        with tempfile.TemporaryDirectory() as tmp:
            cases = dict(run(ROOT, Path(tmp)))
        for case, event in cases.items():
            with self.subTest(case=case):
                calls = event["calls"]
                if "asked" in event:
                    self.assertEqual(event["asked"], 1)
                    self.assertEqual(event["alive"], case != "close-stop")
                    failed = case in ("close-changed", "close-finished")
                    self.assertEqual(event["visible"], failed or case == "close-start-error")
                    if case == "close-start-error":
                        self.assertFalse(event["busy"])
                        self.assertFalse(event["downloading"])
                        self.assertEqual(event["status"], "Launch failed")
                    if failed:
                        self.assertIn("could not be verified", event["status"])
                    actions = ["check", "prepare_install"] if case in ("close", "escape", "close-start-error") else ["check"]
                    self.assertEqual([r["action"] for r in calls], actions)
                    if len(actions) == 2:
                        self.assertEqual(calls[1]["selected"], ["ui"])
                        self.assertEqual(calls[1]["context"]["installed"], cases["update"]["calls"][1]["context"]["installed"])
                    continue
                actions = ["check", "prepare_install"] if case == "update" else ["check"]
                self.assertEqual([r["action"] for r in calls], actions)
                self.assertEqual(calls[0]["selected"], list(PARENT))
                self.assertEqual(calls[0]["context"]["installed"], [])
                expected = [] if case in ("same", "missing") else ["ui"]
                self.assertEqual(event["before"], expected)
                self.assertEqual(event["enabled"], bool(expected))
                self.assertEqual(event["after"], [] if case == "changed" else expected)
        self.assertIn("could not be verified", cases["changed"]["status"])
        captured = cases["update"]["calls"][1]
        self.assertEqual(captured["selected"], ["ui"])
        self.assertEqual(captured["context"]["platform"], "linux-x86_64")
        self.assertEqual({i["id"]: i["version"] for i in captured["context"]["installed"]}, PARENT)

        for variant in ("clean", "permission", "extra"):
            with self.subTest(inventory=variant), tempfile.TemporaryDirectory() as tmp:
                work = Path(tmp)
                transport = Offline()
                transport.sequence = 113
                request = json.loads(json.dumps(captured))
                if variant == "clean":
                    with self.assertRaises(LengthOrHashMismatchError):
                        prepare(work, request, transport, variant)
                    self.assertEqual([u for u in transport.requests if u.startswith(TARGETS)],
                                     [TARGETS + CATALOG[113] + ".components-linux-x86_64.json"])
                else:
                    error = ("Linux primary is not executable" if variant == "permission"
                             else "Undeclared cohort files")
                    with self.assertRaisesRegex(StageError, error):
                        prepare(work, request, transport, variant)
                    self.assertEqual(transport.requests, [])
                self.assertFalse(any(u.endswith(".zip") for u in transport.requests))


if __name__ == "__main__":
    unittest.main(verbosity=2)
