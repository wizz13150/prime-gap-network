"""C28. The real diagnostic labels must distinguish absent, failing and successful checks."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from incident_native import ROOT, build


PROBE = r"""
#include "ui/diagnostic_doctor_view.h"
#include <QApplication>
#include <QLabel>
#include <QToolButton>
#include <iostream>

// runChecks is outside this view test. Never query this computer.
namespace pgn::diagnostics { bool pgnProgram(const QString&) { std::abort(); } }
using namespace pgn::diagnostics;
using State = CheckState;
#define REQUIRE(x) do { if (!(x)) { std::cerr << __LINE__ << " failed: " << #x << '\n'; return 1; } } while (0)

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    std::unique_ptr<QWidget> view(pgn::ui::createDiagnosticDoctorView());
    auto *strip = view->findChild<QLabel*>("pgn-doctor-strip-value-system");
    auto *header = view->findChild<QToolButton*>("pgn-doctor-group-head-system");
    auto *title = view->findChild<QLabel*>("pgn-doctor-title");
    auto *meta = view->findChild<QLabel*>("pgn-doctor-meta");
    REQUIRE(strip && header && title && meta);
    auto show = [&](std::initializer_list<State> states, QString label) {
        QList<Check> list;
        for (auto state : states)
            list.append(Check{QString::number(list.size()), CheckGroup::System, state, "test", "fixture"});
        pgn::ui::presentDiagnosticChecks(view.get(), list, {}, 0);
        std::cerr << strip->text().toStdString() << " / " << title->text().toStdString() << '\n';
        return strip->text() == label && header->text().endsWith(label);
    };
    auto tone = [&] { return view->property("pgn_doctor_tone").toString(); };
    REQUIRE(show({State::Ok, State::Ok, State::Ok, State::Ok, State::NotMeasured, State::NotMeasured,
                  State::NotApplicable}, "4 of 6 OK · 2 not checked yet"));
    REQUIRE(title->text() == "All 4 measured checks passed" && meta->text() == "4 OK · 2 not measured");
    REQUIRE(show({State::Problem, State::NotMeasured, State::Waiting, State::Watch},
                 "0 of 4 OK · 1 problem · 1 to watch · 1 waiting · 1 not checked yet"));
    REQUIRE(tone() == "red" && view->property("pgn_doctor_problems").toInt() == 1);
    REQUIRE(show({State::NotMeasured, State::NotMeasured, State::NotMeasured, State::NotMeasured},
                 "0 of 4 OK · 4 not checked yet"));
    REQUIRE(tone() == "grey" && !title->text().contains("passed"));
    REQUIRE(show({State::Ok, State::Ok}, "All 2 OK") && tone() == "green");
    REQUIRE(show({State::NotApplicable}, "Nothing to check here"));
    REQUIRE(tone() == "grey" && !title->text().contains("passed"));
    return 0;
}
"""


class DiagnosticLabelsTest(unittest.TestCase):
    def test_denominator_and_missing_readings(self):
        with tempfile.TemporaryDirectory() as d:
            folder = Path(d)
            cpp = folder / 'c28.cpp'
            cpp.write_text(PROBE, encoding='utf-8')
            units = ['ui/diagnostic_doctor_view.cpp', 'diagnostics/checks.cpp', 'diagnostics/redaction.cpp']
            exe, env = build(cpp, folder, extra=[ROOT / 'src' / name for name in units])
            subprocess.run([exe], cwd=d, env=env, check=True, timeout=30)
