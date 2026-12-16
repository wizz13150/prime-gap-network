"""A81H. Match the first-run card to the package and to the role read on the next launch."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from incident_native import ROOT, TESTS, build


def main_fragments():
    # Compile the actual two startup decisions, excluding the rest of main and its service launch.
    source = (ROOT / 'src/app/main.cpp').read_text(encoding="utf-8")
    def between(left, right):
        at = source.index(left)
        return source[at:source.index(right, at)]
    return (between("if(goldOnlyTestnet&&pgn::app::issuerFreeGenesis(installedGenesis)",
                    "context.validateCorpusFolder="),
            between("const bool issuerFreeChain=goldOnlyTestnet", "const auto roleTransition="))


CPP = r"""
#include "app/horizon_light_configuration.h"
#include <QTemporaryDir>
#define main existingOverlayTests
#include "first_run_overlay_test.cpp"
#undef main

int main(int argc, char **argv){
    QApplication app(argc, argv);
    try {
        QTemporaryDir storage;
        must(storage.isValid(), "temporary root");
        const QString root=storage.path(), applicationDirectory=root;
        const QString installedGenesis="61589578f155ffb8dd337592e76a11519a726e7154845296afd6a4e18180b37c";
        const bool goldOnlyTestnet=true;
        const QString rolePath=pgn::app::horizonRoleFile(root);
        must(QDir(root).mkpath("EngineRuntime/light"), "prepare package");
        const QString descriptor=QDir(root).filePath("EngineRuntime/light/gateway.json");
        const auto write=[&](QString genesis, QString scheme, QString pin){
            const auto body=QJsonDocument(QJsonObject{
                {"schema","PGN_HORIZON_LIGHT_GATEWAY_V1"}, {"genesis",genesis},
                {"origin",scheme+"://door.invalid:8444"}, {"pin",pin}}).toJson();
            QFile file(descriptor);
            must(file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(body)==body.size(), "write door");
        };
        auto exercise=[&](bool enabled, bool savedLight){
            FirstRunContext context;
            @CARD@
            @ROLE@
            must(issuerFreeChain, "this chain has no fixed issuer");
            must(lightDoors==enabled, "configured door belongs to this chain");
            must(useLocalCore==!(enabled && savedLight), "Full Node default and saved mode");
            must(startupRole.warning.isEmpty()==(enabled || !savedLight), "saved mode explanation");
            const auto launch=pgn::app::lightLaunchEnvironment(root,installedGenesis,{},false,applicationDirectory);
            must(launch.contains("PGN_HORIZON_LIGHT_ORIGIN")==enabled, "same launch descriptor");
            if(enabled) must(launch.value("PGN_HORIZON_LIGHT_ORIGIN")=="https://door.invalid:8444", "no fixed origin");
            Assistant view({}, {1380,970}, false, context.lightMinerUnavailable);
            must(view.full->isChecked() && view.light->isEnabled()==enabled, "card availability");
            view.light->click();
            if(!enabled) {
                press(view.card,Qt::Key_Right);
                must(!view.light->toolTip().isEmpty(), "disabled role has a reason");
            }
            must((view.card->answers().role==HorizonRole::LightMiner)==enabled, "role after interaction");
        };
        qputenv("PGN_HORIZON_LIGHT_ORIGIN","https://stale.invalid:8444");
        qputenv("PGN_HORIZON_LIGHT_PIN",QByteArray(64,'a'));
        exercise(false,false);
        const auto pin=QString(64,'b');
        write(QString(64,'c'),"https",pin);
        exercise(false,false);
        write(installedGenesis,"http",pin);
        exercise(false,false);
        write(installedGenesis,"https","short");
        exercise(false,false);
        write(installedGenesis,"https",pin);
        exercise(true,false);
        must(pgn::app::saveHorizonRole(rolePath,HorizonRole::LightMiner), "save explicit choice");
        exercise(true,true);
        must(QFile::remove(descriptor), "package door removed");
        exercise(false,true);
        std::cout << "A81H OK 7 views" << std::endl;
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << std::endl;
        return 1;
    }
}
"""


class InitialRole(unittest.TestCase):
    def test_only_a_valid_package_door_allows_the_light_role(self):
        card, role = main_fragments()
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            source = directory / "role.cpp"
            source.write_text(CPP.replace("@CARD@", card).replace("@ROLE@", role), encoding="utf-8")
            exe, env = build(source, directory, includes=[TESTS])
            result = subprocess.run([exe], cwd=directory, env=env, capture_output=True, timeout=60, text=True)
            self.assertEqual(result.returncode, 0, result.stderr[-1600:])
            self.assertIn("A81H OK 7 views", result.stdout)


if __name__ == "__main__":
    unittest.main()
