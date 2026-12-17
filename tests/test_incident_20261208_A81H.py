"""A81H. Match the first-run card to the role read on the next launch, whatever the package names."""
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
    if "lightMinerUnavailable" in source:
        raise AssertionError("main.cpp closes the Light Miner card again")
    return between("const bool issuerFreeChain=goldOnlyTestnet", "const auto roleTransition=")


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
        auto exercise=[&](bool savedLight){
            FirstRunContext context;
            @ROLE@
            must(issuerFreeChain, "this chain has no fixed issuer");
            must(useLocalCore==!savedLight, "Full Node default and saved mode");
            must(startupRole.warning.isEmpty(), "nothing to explain");
            must(context.lightMinerUnavailable.isEmpty(), "both roles are offered");
            // Tasks 81 and 82: whatever the package names, the Light Miner waits for the full node it finds itself.
            auto launch=pgn::app::lightLaunchEnvironment(root,installedGenesis,{},false,applicationDirectory);
            must(!pgn::app::preferLightGateway(launch,root+"/runtime/light-gateway",installedGenesis) &&
                 !launch.contains("PGN_HORIZON_LIGHT_ORIGIN"), "no fixed address");
            Assistant view({}, {1380,970}, false, context.lightMinerUnavailable);
            must(view.full->isChecked() && view.light->isEnabled(), "card availability");
            view.light->click();
            must(view.card->answers().role==HorizonRole::LightMiner, "role after interaction");
        };
        qputenv("PGN_HORIZON_LIGHT_ORIGIN","https://stale.invalid:8444");
        qputenv("PGN_HORIZON_LIGHT_PIN",QByteArray(64,'a'));
        exercise(false);
        const auto pin=QString(64,'b');
        const auto named=[&]{return pgn::app::lightLaunchEnvironment(root,installedGenesis,{},false,applicationDirectory).contains("PGN_HORIZON_LIGHT_ORIGIN");};
        must(!named(), "a stale environment names nobody");
        write(QString(64,'c'),"https",pin); must(!named(), "a gateway of another chain"); exercise(false);
        write(installedGenesis,"http",pin); must(!named(), "a gateway without TLS"); exercise(false);
        write(installedGenesis,"https","short"); must(!named(), "a gateway without a full pin"); exercise(false);
        write(installedGenesis,"https",pin); must(named(), "a valid gateway is read"); exercise(false);
        must(pgn::app::saveHorizonRole(rolePath,HorizonRole::LightMiner), "save explicit choice");
        exercise(true);
        must(QFile::remove(descriptor), "nothing named by the package");
        exercise(true);
        std::cout << "A81H OK 7 views" << std::endl;
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << std::endl;
        return 1;
    }
}
"""


class InitialRole(unittest.TestCase):
    def test_the_light_role_is_offered_and_kept_without_any_address(self):
        role = main_fragments()
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            source = directory / "role.cpp"
            source.write_text(CPP.replace("@ROLE@", role), encoding="utf-8")
            exe, env = build(source, directory, includes=[TESTS])
            result = subprocess.run([exe], cwd=directory, env=env, capture_output=True, timeout=60, text=True)
            self.assertEqual(result.returncode, 0, result.stderr[-1600:])
            self.assertIn("A81H OK 7 views", result.stdout)


if __name__ == "__main__":
    unittest.main()
