#pragma once
// What each animation must prove: a fact moves it, the first reading does not, hidden or calm it shows its last image at
// once, at rest nothing is painted, and what one of its images costs.
#include "ui/motion.h"
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QImage>
#include <QPaintEvent>
#include <QPainter>
#include <QProxyStyle>
#include <QThread>
#include <iostream>

namespace bench {
inline int failed = 0;
inline void check(bool ok, const QString& what) { if (!ok) { ++failed; std::cout << "FAIL " << what.toStdString() << std::endl; } }
struct Quiet : QProxyStyle {
    static inline bool on = false;
    int styleHint(StyleHint hint, const QStyleOption* o, const QWidget* w, QStyleHintReturn* d) const override
    { return hint == SH_Widget_Animation_Duration ? (on ? 0 : 200) : QProxyStyle::styleHint(hint, o, w, d); }
};
inline void pass(int ms) { QElapsedTimer t; t.start(); do { qApp->processEvents(); QThread::usleep(300); } while (t.elapsed() < ms); }
// The paintings of a widget and of what lives in it, and how long each took.
class Paints : public QObject {
public:
    explicit Paints(QWidget* on) : on_(on) { on->installEventFilter(this); }
    int count{}; qint64 total{}, worst{}; QRegion last;
    void reset() { count = 0; total = worst = 0; }
    double mean() const { return count ? total / 1e6 / count : 0; }
protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() != QEvent::Paint || inside_) return false;
        inside_ = true;
        last = static_cast<QPaintEvent*>(event)->region();
        QElapsedTimer t; t.start();
        QCoreApplication::sendEvent(watched, event);
        const auto took = t.nsecsElapsed();
        ++count; total += took; worst = std::max(worst, took);
        inside_ = false;
        return true;
    }
private:
    QWidget* on_; bool inside_{};
};
inline QImage shot(QWidget* w, const QString& name = {})
{
    static const QString folder = qApp->arguments().value(1);
    const auto image = w->grab().toImage();
    if (!folder.isEmpty() && !name.isEmpty()) { QDir().mkpath(folder); image.save(folder + "/" + name + ".png"); }
    return image;
}
}  // namespace bench
