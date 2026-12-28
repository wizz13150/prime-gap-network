"""A29. Actual UI selection branch and Core argument builder, without a running process."""
from functools import lru_cache
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

from incident_profile_identity import HERE, TESTS, native, section


@lru_cache(maxsize=1)
def observe(view=None):
    if view is None:
        view = (native.ROOT / 'src/ui/wallet_core_view.cpp').read_text(encoding='utf-8')
    runtime = (native.ROOT / 'src/wallet/core_runtime.cpp').read_text(encoding='utf-8')
    selection = section(view, 'auto deployment=bundle.deployment;', 'setupOpen_=false;management_->finishSetup(error);')
    arguments = section(runtime, 'QStringList args{"-datadir="+profile_.dataDirectory',
                        '// The wallet folder sits beside the chain')
    source = CPP.replace('/* SELECTION */', selection).replace('/* ARGS */', arguments)
    with tempfile.TemporaryDirectory(dir=HERE if HERE != TESTS else None) as tmp:
        folder = Path(tmp).resolve()
        src = folder / 'a29.cpp'
        src.write_text(source, encoding='utf-8')
        if shutil.disk_usage(folder).free <= 1024**3:
            raise RuntimeError("Insufficient free space for the Qt probe")
        exe, env = native.build(src, folder, extra=(native.ROOT / 'src/wallet/core_profile.cpp',))
        env.update(HOME=str(folder), USERPROFILE=str(folder), APPDATA=str(folder),
                   LOCALAPPDATA=str(folder), XDG_CONFIG_HOME=str(folder), XDG_DATA_HOME=str(folder),
                   XDG_CACHE_HOME=str(folder), PGN_HORIZON_HOME=str(folder))
        def execute(task):
            return json.loads(subprocess.check_output([exe, task], cwd=folder, env=env, timeout=15))
        return execute('first'), execute('reopen'), execute('resume')


class A29(unittest.TestCase):
    def test_existing_folder_custom_ports_reopened_without_wallet(self):
        before, pending, after = observe()
        for case in ('ports', 'portsAndPeers'):
            with self.subTest(case=case):
                self.assertIn('-rpcport=38103', before[case]['args'])
                self.assertIn('-port=38104', before[case]['args'])
                self.assertEqual(pending[case]['error'], '')
                self.assertEqual(before[case], after[case])

    def test_pending_setup_still_validates_network_and_current_profile(self):
        _, staged, _ = observe()
        for row in staged.values():
            self.assertTrue(row['stale_rejected'] and row['foreign_rejected'])

    def test_explicit_peers_and_loopback_survive_reopening_the_same_folder(self):
        before, pending, after = observe()
        for case in ('peers', 'loopback'):
            with self.subTest(case=case):
                self.assertIn('-disablewallet=1', before[case]['args'])
                flag = '-connect=' if case == 'loopback' else '-addnode='
                self.assertIn(flag + 'alpha.invalid:39300', before[case]['args'])
                self.assertIn(flag + '[2001:db8::1]:39301', before[case]['args'])
                self.assertEqual(pending[case]['error'], '')
                self.assertEqual(before[case], after[case])


CPP = r"""
#include "app/horizon_first_run.h"
#include "app/horizon_gold_host_config.h"
#include "app/horizon_user_paths.h"
#include "wallet/known_neighbours.h"
#include "wallet/setup_deployment.h"
#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <iostream>

using namespace pgn;
using namespace pgn::wallet;

static void need(bool pass, const QString& reason) {
    if(!pass){ std::cerr << reason.toStdString() << '\n'; std::exit(1); }
}
struct Folder {
    QString path;
    QString runtimeDirectory() const { return path; }
};
static QByteArray saved(const Folder& config) {
    QFile f(config.path+"/wallet-core.json");
    need(f.open(QIODevice::ReadOnly)&&f.size()<32768,"profile read");
    return f.readAll();
}
static QStringList argsOf(const CoreProfile& profile_,const QString& root_,const QString& runtimeDirectory_) {
    std::optional<KnownNeighbours> neighbours_;
    const bool corpusSupported_=false;bool corpusMayBeEnabled_=false; // no Extra corpus in this case
    /* ARGS */
    return args;
}
static QJsonObject observe(QString task, QString kind) {
    const auto home=QDir::currentPath()+"/"+kind, root=home+"/app", data=home+"/node";
    const auto image=root+"/inert.bin";
    const QByteArray bytes("INERT");
    const auto digest=QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
    const Folder config{home+"/config"};
    const Folder *runtime_=&config;
    const bool first=task=="first",custom=kind.startsWith("ports"), relay=kind=="loopback";
    if(first){
        need(QDir().mkpath(root)&&QDir().mkpath(data+"/testnet/blocks"),"isolated empty layout");
        QFile f(image);need(f.open(QIODevice::NewOnly|QIODevice::WriteOnly)&&f.write(bytes)==bytes.size(),"inert image");
    }
    const QStringList peers{"alpha.invalid:39300","[2001:db8::1]:39301"};
    struct Bundled { QJsonObject deployment; };
    const Bundled bundle{QJsonObject{{"product","PGN Core"},{"chain","test"},{"frontend","daemon"},
        {"executable",image},{"executable_sha256",digest},{"genesis_hash",app::GoldTestnetGenesis},
        {"rpc_port",38101},{"peer_port",38102},{"peers",QJsonArray{}}}};
    if(first||task=="reopen") {
        const auto base=first?QByteArray{}:saved(config);
        const WalletSetupSelection choice{data,{},true,true};
        const int loopbackP2pPort=0;
        std::optional<ExistingCoreNetworkSelection> existingNetwork;
        // WalletManagementPanel supplies settings only on the unconfigured path.
        if(first)existingNetwork=ExistingCoreNetworkSelection{custom?38103:38101,custom?38104:38102,
            kind=="ports"?QStringList{}:peers, relay};
        bool stale=false,foreign=false;
        if(!first){
            WalletSetupDeployment local{QJsonDocument::fromJson(base).object(),{}};
            stale=!stageWalletSetupChange(config.path,local,base+"changed").isEmpty();
            local.profile.insert("genesis_hash",QString(64,'f'));
            foreign=!stageWalletSetupChange(config.path,local,base).isEmpty();
            need(!QFileInfo::exists(config.path+"/wallet-pending-setup.json"),"invalid pending profile");
        }
        /* SELECTION */
        if(!first){
            need(saved(config)==base,"active profile changed before activation");
            return {{"error",error},{"stale_rejected",stale},{"foreign_rejected",foreign}};
        }
        need(error.isEmpty(),error);
    }
    auto profile=CoreProfile::fromJson(QJsonDocument::fromJson(saved(config)).object());
    if(!first){
        const auto problem=activatePendingWalletSetup(config.path,root,profile);
        need(problem.isEmpty(),problem);
    }
    need(profile.validate(root).isEmpty()&&profile.walletDisabled&&profile.walletName.isEmpty(),"wallet-free profile");
    need(!QFileInfo::exists(config.path+"/wallet-pending-setup.json"),"pending change left");
    return {{"profile",QJsonDocument::fromJson(saved(config)).object()},
            {"args",QJsonArray::fromStringList(argsOf(profile,root,config.path))}};
}
int main(int argc,char**argv){
    QCoreApplication app(argc,argv);
    need(argc==2&&QDir::currentPath()==QDir::fromNativeSeparators(qEnvironmentVariable("PGN_HORIZON_HOME")),
         "private working directory");
    QJsonObject output;
    for(const QString key:{"ports","peers","portsAndPeers","loopback"})
        output[key]=observe(QString::fromLocal8Bit(argv[1]),key);
    std::cout << QJsonDocument(output).toJson(QJsonDocument::Compact).constData() << '\n';
}
"""
