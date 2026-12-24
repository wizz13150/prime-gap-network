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
    int count{}, whole{}; qint64 total{}, worst{}, wide{}; QRegion last;
    void reset() { count = whole = 0; total = worst = wide = 0; }
    double mean() const { return count ? total / 1e6 / count : 0; }
    double wholeMean() const { return whole ? wide / 1e6 / whole : 0; }
protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() != QEvent::Paint || inside_) return false;
        inside_ = true;
        const auto region = static_cast<QPaintEvent*>(event)->region();
        const bool all = region.boundingRect() == on_->rect() && region.rectCount() == 1;
        QElapsedTimer t; t.start();
        QCoreApplication::sendEvent(watched, event);
        const auto took = t.nsecsElapsed();
        // The painting of a part belongs to a movement; the whole widget may have its own beat.
        if (all) { ++whole; wide += took; } else { ++count; last = region; total += took; worst = std::max(worst, took); }
        inside_ = false;
        return true;
    }
private:
    QWidget* on_; bool inside_{};
};
inline QList<QImage> shots;
inline QImage shot(QWidget* w, bool keep = false)
{
    const auto image = w->grab().toImage();
    if (keep) shots.append(image);
    return image;
}
// The kept images one above the other, in the folder given on the command line.
inline void sheet(const QString& name)
{
    const QString folder = qApp->arguments().value(1);
    int wide = 0, high = 0;
    for (const auto& one : shots) { wide = std::max(wide, one.width()); high += one.height() + 6; }
    if (!folder.isEmpty() && high) {
        QDir().mkpath(folder);
        QImage all(wide, high, QImage::Format_RGB32); all.fill(QColor("#5a5a5a"));
        QPainter p(&all); int y = 0;
        for (const auto& one : shots) { p.drawImage(0, y, one); y += one.height() + 6; }
        p.end(); all.save(folder + "/" + name + ".png");
    }
    shots.clear();
}
}  // namespace bench
