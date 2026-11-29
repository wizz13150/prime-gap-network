#pragma once

#include <QJsonObject>
#include <QString>

#include <functional>

class QWidget;

namespace pgn::ui {
using NumberLensReply = std::function<void(QJsonObject, QString)>;
using NumberLensRead = std::function<void(NumberLensReply)>;
QWidget* createNumberLensViews(NumberLensRead read, QWidget* parent = nullptr);
}
