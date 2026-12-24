#include "ui/motion.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QPaintEvent>
#include <QProxyStyle>
#include <QThread>
#include <iostream>

using namespace pgn::ui;
static int failed = 0;
static void check(bool ok, const char* what) { if (!ok) { ++failed; std::cout << "FAIL " << what << std::endl; } }
struct Quiet : QProxyStyle {
    static inline bool on = false;
    int styleHint(StyleHint hint, const QStyleOption* o, const QWidget* w, QStyleHintReturn* d) const override
    { return hint == SH_Widget_Animation_Duration ? (on ? 0 : 200) : QProxyStyle::styleHint(hint, o, w, d); }
};
struct Painted : QWidget {
    int paints{};
    QRegion last;
    void paintEvent(QPaintEvent* e) override { ++paints; last = e->region(); }
};
int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    app.setStyle(new Quiet);
    if (calmMotion()) { std::cout << "SKIP this Windows shows no animations" << std::endl; return 0; }
    const auto pass = [&](int ms) { QElapsedTimer t; t.start(); while (t.elapsed() < ms) { app.processEvents(); QThread::msleep(1); } };

    motion::Watched<int> height;
    check(!height.change(985), "the first reading moved something");
    check(!height.change(985), "the same height moved something");
    check(height.change(986) == 985, "a new height did not tell the one before");
    height.forget();
    check(!height.change(12), "another chain is a first reading");

    check(motion::part(.1, .2, .6) == 0 && qFuzzyCompare(motion::part(.4, .2, .6), .5) && motion::part(.9, .2, .6) == 1, "a step of a movement");
    check(motion::between(QColor("#000000"), QColor("#ffffff"), 1.) == QColor("#ffffff"), "a colour ends on the asked one");

    Painted view;
    view.resize(400, 300);
    int done = 0;
    auto* m = new motion::Motion(&view, [] { return QRect(10, 10, 40, 20); });
    m->onDone = [&] { ++done; };
    m->play();
    check(!m->moving() && m->at() == 1 && done == 1, "a hidden widget moved");
    view.show();
    pass(60);
    view.paints = 0;
    pass(200);
    check(view.paints == 0, "a widget at rest was painted");
    m->play(motion::Change);
    check(m->moving() && m->at() == 0, "the movement did not start from the image before");
    pass(60);
    check(m->at() > 0 && m->at() < 1, "nothing in between");
    check(view.last.boundingRect().size() == QSize(40, 20), "more than its own area was painted");
    pass(320);
    check(!m->moving() && m->at() == 1 && done == 2, "the movement did not end");
    const int after = view.paints;
    pass(200);
    check(view.paints == after && after <= 24, "it was still painted after its end");
    m->play(5000);
    m->hold(2500);
    const auto still = m->at();
    pass(50);
    check(m->at() == still && still > 0 && still < 1, "a held instant did not stay");
    view.hide();
    check(!m->moving() && m->at() == 1 && done == 3, "a widget being hidden went on moving");
    view.show();
    Quiet::on = true;
    m->play();
    check(!m->moving() && m->at() == 1 && done == 4, "it moved although animations are off");
    std::cout << (failed ? "FAILED motion" : "PASS motion") << std::endl;
    return failed ? 1 : 0;
}
