#pragma once
// Two miners must not show the same public name (Alex, 9 Dec 2026).
//
// A published name is permanent, so the check runs just before the signed
// consent is sent. It reads what this Horizon can learn from its node or its
// Work service: the all-time leaderboard, page by page, with the name each
// ranked miner or profile currently shows.
//
// LIMIT, stated plainly: this is not the whole registry. The network offers no
// "who holds this name" lookup and no list of every published name. A profile
// that published a name but has no ranked activity yet is invisible here, and
// only the first MaximumRows ranked rows are read. The check therefore catches
// every duplicate of a ranked miner, not every duplicate. A complete guarantee
// needs a uniqueness rule in PGN Core itself.
#include "social/social_leaderboard.h"
#include "social/social_leaderboard_names.h"
#include "social/social_link_flow.h"
#include "social/social_name_opening.h"

#include <QObject>
#include <QPointer>
#include <QSet>
#include <functional>
#include <memory>

namespace pgn::social {

// "Dejan", "dejan" and "DEJAN " are the same name for a reader.
inline QString publicNameKey(const QString& name)
{
    return name.normalized(QString::NormalizationForm_KC).simplified().toCaseFolded();
}

enum class NameAvailability { Free, Taken, Unknown };

struct NameVerdict {
    NameAvailability state{NameAvailability::Unknown};
    QString detail;      // why it is unknown, or who shows the name
    int rowsRead{};      // ranked miners or profiles compared
    bool complete{};     // false when the ranking is longer than MaximumRows
};

inline constexpr auto publicNameTakenReason = "Another miner already shows this name. Choose another name in PROFILE.";
inline constexpr auto publicNameUncheckedReason = "Horizon could not check yet that this name is free. It will try again.";

using NameAvailabilityCheck = std::function<void(QString, QSet<QString>, std::function<void(NameVerdict)>)>;
using LeaderboardPageReader = std::function<void(ReadRequest, Services::Reply)>;

// The label a leaderboard row carries, without the fingerprint added for display.
inline QString leaderboardRowLabel(const Miner& miner)
{
    if (miner.publicIdentity && !miner.publicIdentity->displayName.isEmpty()) return miner.publicIdentity->displayName;
    const auto anonymous = publicIdentityDisplayName(miner.id);
    if (miner.name == anonymous) return {};
    const auto suffix = QStringLiteral(" · ") + miner.id.left(8) + QStringLiteral("…") + miner.id.right(6);
    return miner.name.endsWith(suffix) ? miner.name.chopped(suffix.size()) : QString{};
}

class PublicNameAvailability final : public QObject {
public:
    static constexpr int MaximumRows = 500;

    // pages: the all-time leaderboard of this node or Work service.
    // names: the name each listed operator currently shows (may be empty).
    PublicNameAvailability(Identity identity, LeaderboardPageReader pages, LeaderboardNameReader names, QObject* parent = nullptr)
        : QObject(parent), identity_(std::move(identity)), pages_(std::move(pages)), names_(std::move(names)) {}

    // own: the row identifiers of this very miner and profile, never a conflict.
    void check(const QString& name, const QSet<QString>& own, std::function<void(NameVerdict)> done)
    {
        const auto key = publicNameKey(name);
        if (key.isEmpty() || !pages_ || !identity_.valid()) {
            done({NameAvailability::Unknown, QString::fromLatin1(publicNameUncheckedReason), 0, false});
            return;
        }
        auto run = std::make_shared<Run>();
        run->key = key;
        run->own = own;
        run->done = std::move(done);
        page(run, {});
    }

private:
    struct Run {
        QString key;
        QSet<QString> own;
        std::function<void(NameVerdict)> done;
        int rows{};
        bool finished{};
        void finish(NameAvailability state, QString detail, bool complete)
        {
            if (finished) return;
            finished = true;
            done({state, std::move(detail), rows, complete});
        }
    };

    Identity identity_;
    LeaderboardPageReader pages_;
    LeaderboardNameReader names_;

    static QString holder(const QString& id) { return QStringLiteral("shown by ") + id.left(8) + QStringLiteral("…") + id.right(6); }

    void page(const std::shared_ptr<Run>& run, const QString& cursor)
    {
        const QPointer<PublicNameAvailability> weak(this);
        const ReadRequest request{Section::Miners, identity_, Window::AllTime, cursor, 100};
        pages_(request, [weak, run, cursor](Snapshot snapshot, QString error) {
            if (!weak || run->finished) return;
            if (!error.isEmpty() || !snapshot.leaderboardPeriod) {
                run->finish(NameAvailability::Unknown, error.isEmpty() ? QString::fromLatin1(publicNameUncheckedReason) : error, false);
                return;
            }
            QStringList others;
            for (const auto& miner : snapshot.miners) {
                if (run->own.contains(miner.id)) continue;
                ++run->rows;
                others.append(miner.id);
                if (publicNameKey(leaderboardRowLabel(miner)) == run->key) {
                    run->finish(NameAvailability::Taken, holder(miner.id), false);
                    return;
                }
            }
            const auto next = snapshot.nextCursor;
            const auto proceed = [weak, run, next, cursor] {
                if (!weak || run->finished) return;
                if (next.isEmpty()) { run->finish(NameAvailability::Free, {}, true); return; }
                // A cursor that does not advance, or a ranking beyond the bound: stop reading.
                if (next == cursor || run->rows >= MaximumRows) { run->finish(NameAvailability::Free, {}, false); return; }
                weak->page(run, next);
            };
            if (!weak->names_ || others.isEmpty()) { proceed(); return; }
            weak->names_(*snapshot.leaderboardPeriod, others, [weak, run, proceed](QHash<QString, QString> shown, QString failure) {
                if (!weak || run->finished) return;
                if (!failure.isEmpty()) { run->finish(NameAvailability::Unknown, failure, false); return; }
                for (auto it = shown.cbegin(); it != shown.cend(); ++it) {
                    if (run->own.contains(it.key()) || publicNameKey(it.value()) != run->key) continue;
                    run->finish(NameAvailability::Taken, holder(it.key()), false);
                    return;
                }
                proceed();
            });
        });
    }
};

// Puts the check in front of the submission of a first name. A name found
// elsewhere is refused before anything leaves this computer, and `taken` is told
// so the saved agreement can be withdrawn. A check that cannot be made refuses
// too: the caller's retry (1, 2, 4... minutes) asks again.
inline NameLinkServices guardNameSubmission(NameLinkServices services, NameAvailabilityCheck check,
                                            std::function<void(QString)> taken)
{
    auto submit = services.submit;
    services.submit = [submit, check, taken](NameLinkIntent intent, QByteArray source,
                                             std::function<void(QJsonObject, QString)> done) {
        NameLinkPacket packet;
        const bool decoded = decodeNameLinkPacket(source, intent.session.genesis, packet).isEmpty();
        const auto name = decoded && !intent.nameOpening.isEmpty() ? nameOpeningLabel(packet.statement, intent.nameOpening) : QString{};
        if (!check || !submit || intent.action != QLatin1String("bind") || name.isEmpty()) {
            if (submit) submit(std::move(intent), std::move(source), std::move(done));
            else done({}, QStringLiteral("Name submission is unavailable."));
            return;
        }
        QSet<QString> own{packet.statement["operator_id"].toString(), activityProfileId(intent.socialScript)};
        if (!intent.nativeScript.isEmpty()) own.insert(activityProfileId(intent.nativeScript));
        check(name, own, [submit, taken, intent, source, done, name](NameVerdict verdict) {
            if (verdict.state == NameAvailability::Free) { submit(intent, source, done); return; }
            if (verdict.state == NameAvailability::Taken) {
                if (taken) taken(name);
                done({}, QString::fromLatin1(publicNameTakenReason));
                return;
            }
            done({}, verdict.detail.isEmpty() ? QString::fromLatin1(publicNameUncheckedReason)
                                              : QString::fromLatin1(publicNameUncheckedReason) + QStringLiteral(" (") + verdict.detail.left(200) + QStringLiteral(")"));
        });
    };
    return services;
}

}  // namespace pgn::social
