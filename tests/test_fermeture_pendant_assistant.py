"""WIZZ, 18 dec. 2026 : pendant l'assistant ouvert avant la fenetre, le canal repondait « not-ready » a close.

Un retour arriere a distance ne pouvait donc pas fermer Horizon. On compile ici le vrai traitement de close du canal
et la vraie attente de l'assistant, extraits de main.cpp : close ferme Horizon comme une demande de quitter pendant
l'assistant (main garde alors les choix deja la et rend la main), et ne vise jamais un assistant deja termine.
"""
from pathlib import Path
import subprocess
import tempfile
import unittest

from incident_native import ROOT, TESTS, build


def main_fragments():
    source = (ROOT / 'src/app/main.cpp').read_text(encoding="utf-8")
    def between(left, right):
        at = source.index(left)
        return source[at:source.index(right, at)]
    return (between('if(!closeOwned){socket->write("not-ready', '}else if(command.startsWith("start:")'),
            between("firstRunWindow->card()->onDone=[&outcome,&waiting]", "pgn::app::FirstRunHooks hooks;"))


CPP = r"""
#define main existingOverlayTests
#include "first_run_overlay_test.cpp"
#undef main
#include <functional>
#include <memory>

struct FakeSocket {
    QByteArray said;
    void write(const char* text){ said += text; }
    void flush(){}
};

int main(int argc, char **argv){
    QApplication app(argc, argv);
    try {
        FakeSocket fake;
        FakeSocket* socket = &fake;
        std::function<void()> closeOwned;
        const auto channelClose = [&]{
            @CLOSE@
        };
        const auto spin = [](int ms){ QEventLoop loop; QTimer::singleShot(ms, &loop, &QEventLoop::quit); loop.exec(); };

        // 1. close arrives while the assistant is open: Horizon quits without an answer.
        {
            FirstRunContext context;
            auto firstRunWindow = std::make_unique<FirstRunWindow>(std::move(context));
            std::optional<std::pair<FirstRunResult, FirstRunAnswers>> outcome;
            QEventLoop waiting;
            QTimer::singleShot(300, &app, [&]{ channelClose(); });
            QTimer::singleShot(5000, &waiting, &QEventLoop::quit);  // never hang when close is refused
            @ASSISTANT@
            must(fake.said == "closing\n", "the channel accepts close while the assistant is open, it said: " + fake.said.toStdString());
            must(!outcome, "Horizon quits without an answer, so main keeps the choices already here and returns");
            must(!closeOwned, "no close is left pointing at the finished assistant");
        }
        // 2. The user answers: the assistant ends as before, and until the window exists close is not ready.
        {
            fake.said.clear();
            FirstRunContext context;
            auto firstRunWindow = std::make_unique<FirstRunWindow>(std::move(context));
            std::optional<std::pair<FirstRunResult, FirstRunAnswers>> outcome;
            QEventLoop waiting;
            QTimer::singleShot(200, &app, [&]{ firstRunWindow->card()->onDone(FirstRunResult::Completed, FirstRunAnswers{}); });
            QTimer::singleShot(5000, &waiting, &QEventLoop::quit);
            @ASSISTANT@
            must(outcome && outcome->first == FirstRunResult::Completed, "an answer still ends the assistant");
            must(!closeOwned, "the close of the assistant ends with it");
            channelClose();
            must(fake.said == "not-ready\n", "between the assistant and the window close is not ready, as before");
        }
        // 3. close accepted, then the assistant ends within its 50 ms: nothing is called on an empty close.
        {
            fake.said.clear();
            closeOwned = []{};
            channelClose();
            closeOwned = nullptr;
            spin(200);
            must(fake.said == "closing\n", "close was accepted");
        }
        std::cout << "FERMETURE OK 3 cas" << std::endl;
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << std::endl;
        return 1;
    }
}
"""


class FermeturePendantAssistant(unittest.TestCase):
    def test_close_ferme_horizon_pendant_l_assistant(self):
        close, assistant = main_fragments()
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            source = directory / "fermeture.cpp"
            source.write_text(CPP.replace("@CLOSE@", close).replace("@ASSISTANT@", assistant), encoding="utf-8")
            exe, env = build(source, directory, includes=[TESTS])
            result = subprocess.run([exe], cwd=directory, env=env, capture_output=True, timeout=60, text=True)
            self.assertEqual(result.returncode, 0, result.stderr[-1600:])
            self.assertIn("FERMETURE OK 3 cas", result.stdout)


if __name__ == "__main__":
    unittest.main()
