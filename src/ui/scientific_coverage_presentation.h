#pragma once
#include <QJsonObject>
#include <QString>
#include <QStringList>
namespace pgn::ui {
struct ScientificCoveragePresentation {
    QString text, tooltip;
    bool available{};
    qint64 confirmedTickets{-1};
    QString firstMissing;
    // The whole domain, by bit length: where the consecutive search stands. Numbers below the origin never count as done.
    int firstBits{},lastBits{},bits{};
    // skipped: the part of the box that lies before the origin, as a share of the whole box.
    double domainDone{},skipped{};
    QString domainPercent,searchedFrom,searchedTo,searched;
    // The range under way: one step of the third digit of the numbers, 1.50e20 to 1.51e20.
    QString rangeFrom,rangeTo,rangePercent;
    double rangeDone{};
    qint64 rangeTickets{},rangeTotal{};
    // The next tickets nobody holds yet, lowest first, when the issuer gave them. Empty otherwise.
    QStringList nextUnissued;
};
ScientificCoveragePresentation scientificCoveragePresentation(const QJsonObject& snapshot);
}
