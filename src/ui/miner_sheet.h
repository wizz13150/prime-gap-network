// The sheet of a miner under its row of the leaderboard, drawn by the page of the mockup Alex chose (25 Dec 2026):
// what the ranking says to that page, and where the page stands. The page itself lives in miner_page.cpp.
#pragma once

#include "social/social_name_availability.h"
#include "social/social_miner_career.h"
#include "social/social_miner_profile.h"
#include "ui/social_face_cache.h"

#include <QCryptographicHash>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QWidget>
#include <functional>

namespace pgn::ui {

// A native surface over the view that owns it. Whoever shows it says what it reads and which part of it is in sight.
class MinerSheet : public QWidget {
public:
    using QWidget::QWidget;
    virtual void warm() = 0;                             // the page is loaded before the first row is opened
    virtual bool usable() const = 0;                     // false: no web component on this computer
    virtual void present(const QJsonObject& packet) = 0;
    // sheet: the whole sheet; seen: the part of it the table shows. Both in the coordinates of the parent.
    virtual void place(const QRect& sheet, const QRect& seen) = 0;
    virtual void cover(const QRect& sheet, const QRect& seen) = 0;   // a dialog opens: over the whole parent
    std::function<void(const QJsonObject&)> onCommand;
    std::function<void()> onReady;                       // loaded, or found not usable
};

inline QJsonValue minerSheetNumber(const social::Counter& counter)
{
    return counter.value ? QJsonValue(*counter.value) : QJsonValue(QJsonValue::Null);
}

// One row of the ranking, for its own sheet or beside another one.
inline QJsonObject minerSheetRow(const social::Miner& miner, const social::MinerProfile& profile, bool linkable)
{
    // The sheet writes the identity on its own line: the name stands alone.
    const auto label = social::leaderboardRowLabel(miner);
    const auto name = label.isEmpty() ? SocialDisplayName(miner.id, miner.name) : label;
    QJsonArray rosettes, periods;
    for (const auto& count : miner.rosettes) rosettes.append(minerSheetNumber(count));
    for (const auto& [label, positions] : profile.periods) periods.append(label + " " + positions);
    QJsonObject row{{"id", miner.id}, {"name", name}, {"rank", profile.rank}, {"own", profile.own}, {"linkable", linkable},
        {"initials", SocialAvatarInitials(miner.id, name)}, {"colour", SocialAvatarColor(miner.id).name()},
        {"p", minerSheetNumber(miner.validatedSearchPositions)}, {"n", minerSheetNumber(miner.ticketsValidated)},
        {"a", minerSheetNumber(miner.validatedAudits)}, {"reported", minerSheetNumber(miner.ticketsReported)},
        {"m", rosettes}, {"periods", periods}};
    if (profile.share) row.insert("share", QString(*profile.share).remove(' ').remove('%'));
    if (const auto& last = miner.lastActivityHeight.value) row.insert("last", last->toLongLong());
    row.insert("keys", !profile.signingKeys ? QStringLiteral("No public name linked")
        : QStringLiteral("%1%2 signing key%3").arg(*profile.signingKeys).arg(profile.signingKeysComplete ? QString{} : QStringLiteral("+"),
              *profile.signingKeys == 1 ? QString{} : QStringLiteral("s")));
    if (const auto& gap = miner.largestRecordedGap.value) {
        QJsonObject largest{{"length", gap->toLongLong()}};
        if (miner.largestGapMerit) largest.insert("merit", miner.largestGapMerit->hundredths / 100.);
        row.insert("gap", largest);
    }
    return row;
}

// The Golds of the chain from a height on. owners: which miner of the ranking signs with a key.
inline QJsonObject minerSheetChain(const social::MinedGolds& chain, int from, const QHash<QString, QString>& owners)
{
    QJsonArray names, golds;
    QHash<QString, int> places;
    for (int height = from + 1; height <= int(chain.size()); ++height) {
        const auto& gold = chain[height - 1];
        if (gold.owner.isEmpty()) { golds.append(QJsonArray{gold.time, -1, QJsonValue::Null, QJsonValue::Null, "", 0}); continue; }
        const auto name = owners.value(gold.owner, gold.owner);
        auto place = places.constFind(name);
        if (place == places.cend()) { place = places.insert(name, int(names.size())); names.append(name); }
        golds.append(QJsonArray{gold.time, *place, qint64(gold.gap), std::isfinite(gold.merit) ? QJsonValue(gold.merit) : QJsonValue(QJsonValue::Null),
            gold.ticket, gold.rosettes});
    }
    return {{"owners", names}, {"gold", golds}, {"from", from}};
}

// The identity in the ranking of a key: the hash of its script.
inline QString minerSheetKeyId(const QString& script)
{
    return QCryptographicHash::hash(QByteArray::fromHex(script.toLatin1()), QCryptographicHash::Sha256).toHex();
}

}
