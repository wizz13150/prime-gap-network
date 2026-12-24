#pragma once
#include <QApplication>
#include <QElapsedTimer>
#include <QEvent>
#include <QThread>
#include <QWidget>

// How often a widget is painted while nothing happens: at rest the answer must be never.
struct PaintsAtRest : QObject {
    int count{};
    bool eventFilter(QObject*, QEvent* event) override { count += event->type() == QEvent::Paint; return false; }
    static int during(QWidget* widget, int ms) {
        PaintsAtRest paints;
        const auto wait = [](int time) { QElapsedTimer clock; clock.start(); while (clock.elapsed() < time) { QApplication::processEvents(); QThread::msleep(1); } };
        wait(60);
        widget->installEventFilter(&paints);
        wait(ms);
        return paints.count;
    }
};
