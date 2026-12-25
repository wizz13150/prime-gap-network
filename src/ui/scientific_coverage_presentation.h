#pragma once
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>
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
    // Its confirmed tickets, wherever they are in it (Alex, 25 Dec 2026): the page does not give them, the node counts
    // them between rangeStart and rangeEnd. -1 until then.
    qint64 rangeTickets{-1},rangeTotal{};
    QString rangeStart,rangeEnd;
    // The same tickets, box by box from the first to the last (Alex, 25 Dec 2026): the share confirmed in each. Empty until
    // the node counted them. firstHole: where the first missing ticket stands in the window, from 0 to 1; -1 outside it.
    static constexpr int RangeBoxes=50;
    QVector<double> rangeBoxes;double firstHole{-1};
    void countRange(qint64 tickets);
    // The next tickets nobody holds yet, lowest first, when the issuer gave them. Empty otherwise.
    QStringList nextUnissued;
};
ScientificCoveragePresentation scientificCoveragePresentation(const QJsonObject& snapshot);
}
