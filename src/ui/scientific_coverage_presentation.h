#pragma once
#include <QJsonObject>
#include <QString>
namespace pgn::ui {
struct ScientificCoveragePresentation {
    QString text, tooltip;
    bool available{};
    QString richText;
    qint64 confirmedTickets{-1};
};
ScientificCoveragePresentation scientificCoveragePresentation(const QJsonObject& snapshot);
}
