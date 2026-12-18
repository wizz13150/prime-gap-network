"""Alex, 18 dec. 2026 : « L'assistant ne doit pas se lancer depuis une mise a jour internet, mais seulement depuis une
release fraichement telechargee. »

On compile le vrai fragment de main.cpp qui prepare le lancement de l'assistant, puis la vraie decision
(horizon_first_run.h). Une copie installee par l'updater (<etat>/installation/cohorts/<20 hex>) ne montre pas
l'assistant et note sa version comme vue ; une release posee ailleurs le montre toujours. Apres l'updater, la
fenetre ne cree plus d'assistant par-dessus elle.
"""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

from incident_native import ROOT, build


def main_source():
    return (ROOT / 'src/app/main.cpp').read_text(encoding="utf-8")


def launch_fragment(source):
    at = source.index("launch.arguments=startupArguments;")
    return source[at:source.index("launch.dataMovedOrReset=", at)]


CPP = r"""
#include "app/horizon_first_run.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <iostream>
#include <stdexcept>

static void must(bool condition, const char* why){ if(!condition) throw std::runtime_error(why); }

int main(int argc, char **argv){
    QCoreApplication app(argc, argv);
    try {
        QTemporaryDir place;
        must(place.isValid(), "temporary folder");
        const QString updateState = place.filePath("update-state");
        const QStringList startupArguments{"PGN-Horizon.exe"};
        const bool goldOnlyTestnet = true;
        struct { bool developerLegacy{}; } startup;
        const auto decide = [&](const QString& applicationDirectory, const char* settingsName){
            must(QDir().mkpath(applicationDirectory), "program folder");
            QSettings settings(place.filePath(settingsName), QSettings::IniFormat);
            settings.setValue(pgn::app::first_run_key::version, "0.1.0-beta.130");
            pgn::app::markFirstRun(settings, "completed");
            pgn::app::FirstRunLaunch launch;
            @LAUNCH@
            launch.version = "0.1.0-beta.131";
            const auto decision = pgn::app::beginFirstRun(settings, launch);
            return std::make_pair(decision, settings.value(pgn::app::first_run_key::version).toString());
        };
        const auto updater = decide(updateState + "/installation/cohorts/abcdef0123456789abcd", "updater.ini");
        must(updater.first != pgn::app::FirstRunDecision::Show, "a version installed by the updater does not show the assistant");
        must(updater.second == "0.1.0-beta.131", "and it is noted as seen");
        const auto downloaded = decide(place.filePath("b71"), "downloaded.ini");
        must(downloaded.first == pgn::app::FirstRunDecision::Show, "a release downloaded or put in place by hand shows it");
        std::cout << "ASSISTANT OK 2 cas" << std::endl;
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << std::endl;
        return 1;
    }
}
"""


class AssistantPasApresUpdater(unittest.TestCase):
    def test_pas_d_assistant_par_dessus_la_fenetre(self):
        source = main_source()
        self.assertIsNone(re.search(r"FirstRunWindow\([^;]*&window\)", source),
                          "apres l'updater, aucun assistant n'est cree par-dessus la fenetre")

    def test_version_de_l_updater_notee_sans_assistant(self):
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            source = directory / "updater.cpp"
            source.write_text(CPP.replace("@LAUNCH@", launch_fragment(main_source())), encoding="utf-8")
            exe, env = build(source, directory)
            result = subprocess.run([exe], cwd=directory, env=env, capture_output=True, timeout=60, text=True)
            self.assertEqual(result.returncode, 0, result.stderr[-1600:])
            self.assertIn("ASSISTANT OK 2 cas", result.stdout)


if __name__ == "__main__":
    unittest.main()
