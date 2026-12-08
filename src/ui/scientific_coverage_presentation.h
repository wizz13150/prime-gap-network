#pragma once
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <functional>
namespace pgn::ui {
struct ScientificCoveragePresentation {
    QString text, tooltip;
    bool available{};
    QString richText;
    qint64 confirmedTickets{-1};
    // The next tickets nobody holds yet, lowest first, when the issuer gave them. Empty otherwise.
    QStringList nextUnissued;
};
// Width in pixels of the value line of one summary cell, and of a text in that line's font.
struct CoverageLayout {
    int cellWidth{-1};
    std::function<int(const QString&)> textWidth;
};
// "Next unissued" lists as many tickets as fit in its cell. When not even one fits with the others,
// it shows the first one and the gap from the first unconfirmed ticket to it.
ScientificCoveragePresentation scientificCoveragePresentation(const QJsonObject& snapshot,const CoverageLayout& layout={});
}
