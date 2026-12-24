#pragma once
#include "ui/node_presence.h"
#include <QMessageBox>
#include <QPushButton>

namespace pgn::ui {
// "Restart node" once the node was asked to stop and start again. error: why it was not. The button tells what it waits
// for and always comes back. A refusal, a stop or a silence is told in a box; a slow start only in the tooltip.
inline void followRestartedNode(QPushButton* button, QWidget* window, const QWidget* node, const QString& error,
                                int silenceMs = 180000, int everyMs = 500, int longestMs = 600000)
{
    const auto back = [button = QPointer<QPushButton>(button), window = QPointer<QWidget>(window)](const QString& why, bool failed) {
        if (button) {
            button->setText(QStringLiteral("Restart node"));
            button->setToolTip(why);
            button->setEnabled(true);
        }
        if (!failed || !window || window->property("pgn_closing").toBool()) return;
        QMessageBox box(QMessageBox::Warning, QStringLiteral("Restart node"), {}, QMessageBox::Ok, window);
        box.setTextFormat(Qt::PlainText);  // the reason comes from another program
        box.setText(why);
        box.exec();
    };
    if (!error.isEmpty() || !button) return back(error, !error.isEmpty());
    button->setText(QStringLiteral("Node still starting\u2026"));
    giveBackWhenNodeAnswers(button, node, back, [button = QPointer<QPushButton>(button)](const QString& words) { if (button) button->setText(words); },
                            silenceMs, everyMs, longestMs);
}
} // namespace pgn::ui
