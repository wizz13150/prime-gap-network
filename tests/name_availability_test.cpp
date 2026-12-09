// Two miners must not show the same public name (social/social_name_availability.h).
// Just before a first name is sent, Horizon compares it with the names of the ranked
// miners it can read. A name found elsewhere is not sent and the agreement is withdrawn;
// a check that cannot be made sends nothing either. The limit is tested too: only the
// first 500 ranked rows are read, and the verdict then says it is not complete.
#include "app/horizon_light_public_name.h"
#include "social/social_name_availability.h"
#include "ui/public_profile_store.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <iostream>

using namespace pgn;

namespace {

int checks = 0;
void need(bool ok, const char* what)
{
    if (!ok) { std::cerr << "FAIL " << what << '\n'; std::exit(1); }
    ++checks;
}
void spin(int milliseconds)
{
    QElapsedTimer clock;
    clock.start();
    while (clock.elapsed() < milliseconds) QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
}

const QString genesis(64, 'a');
const social::Identity identity{genesis, "0014" + QString(40, 'b')};

QString operatorId(int index) { return QString::number(index).rightJustified(64, '0'); }

// A ranking of `total` miners served 100 at a time. labels: the name carried by a row;
// shown: the name the network currently shows for an operator.
struct Ranking {
    int total{};
    QHash<int, QString> labels, shown;
    QString pageError, nameError;
    int pagesRead{}, namesRead{};

    social::LeaderboardPageReader pages()
    {
        return [this](social::ReadRequest request, social::Services::Reply done) {
            ++pagesRead;
            if (!pageError.isEmpty()) { done({}, pageError); return; }
            const int offset = request.cursor.isEmpty() ? 0 : request.cursor.section(':', 1, 1).toInt();
            social::Snapshot page;
            page.identity = request.identity;
            page.section = social::Section::Miners;
            social::LeaderboardPeriod period{QString(64, 'd'), 90, {}};
            period.total = total;
            page.leaderboardPeriod = period;
            for (int i = offset; i < qMin(total, offset + request.limit); ++i) {
                social::Miner miner;
                miner.id = operatorId(i);
                miner.name = social::publicIdentityDisplayName(miner.id, labels.value(i));
                page.miners.append(miner);
            }
            if (offset + request.limit < total) page.nextCursor = QString(64, 'd') + ":" + QString::number(offset + request.limit);
            done(std::move(page), {});
        };
    }
    social::LeaderboardNameReader names()
    {
        return [this](social::LeaderboardPeriod, QStringList operators, social::LeaderboardNamesReply done) {
            ++namesRead;
            if (!nameError.isEmpty()) { done({}, nameError); return; }
            QHash<QString, QString> result;
            for (const auto& id : operators) {
                const auto name = shown.value(id.toInt());
                if (!name.isEmpty()) result.insert(id, name);
            }
            done(result, {});
        };
    }
    social::NameVerdict check(const QString& name, const QSet<QString>& own = {})
    {
        social::PublicNameAvailability availability(identity, pages(), names());
        social::NameVerdict verdict;
        bool answered = false;
        availability.check(name, own, [&](social::NameVerdict value) { verdict = value; answered = true; });
        need(answered, "the verdict arrives");
        return verdict;
    }
};

void keys()
{
    need(social::publicNameKey("Dejan") == social::publicNameKey("dejan"), "case does not make a new name");
    need(social::publicNameKey("  Wizz   31 ") == social::publicNameKey("wizz 31"), "spaces do not make a new name");
    need(social::publicNameKey("Wizz_31") != social::publicNameKey("Wizz 31"), "different characters are different names");
    need(social::publicNameKey(QString::fromUtf8("\xef\xbc\xa1" "da")) == social::publicNameKey("Ada"), "a full-width letter is the same letter");

    social::Miner miner;
    miner.id = operatorId(7);
    miner.name = social::publicIdentityDisplayName(miner.id);
    need(social::leaderboardRowLabel(miner).isEmpty(), "an anonymous row carries no name");
    miner.name = social::publicIdentityDisplayName(miner.id, "Robert");
    need(social::leaderboardRowLabel(miner) == "Robert", "the row label without its fingerprint");
    miner.publicIdentity = social::PublicIdentity{miner.id, "Roberta", {}, true, {}};
    need(social::leaderboardRowLabel(miner) == "Roberta", "the verified label wins");
}

void verdicts()
{
    using social::NameAvailability;
    {
        Ranking ranking;  // a chain nobody mined yet
        const auto verdict = ranking.check("Wizz_31");
        need(verdict.state == NameAvailability::Free && verdict.complete && verdict.rowsRead == 0, "an empty ranking: the name is free");
    }
    {
        Ranking ranking;
        ranking.total = 230;
        ranking.labels.insert(4, "Robert");
        ranking.shown.insert(205, "Dejan");
        auto verdict = ranking.check("Wizz_31");
        need(verdict.state == NameAvailability::Free && verdict.complete && verdict.rowsRead == 230 && ranking.pagesRead == 3 &&
             ranking.namesRead == 3, "every page of the ranking is compared");
        verdict = ranking.check("robert");
        need(verdict.state == NameAvailability::Taken && verdict.detail.contains(operatorId(4).left(8)), "a name carried by a row is taken");
        verdict = ranking.check("DEJAN ");
        need(verdict.state == NameAvailability::Taken && verdict.detail.contains(operatorId(205).left(8)),
             "a name the network shows on a later page is taken");
        // The same name on this miner's own rows is no conflict.
        verdict = ranking.check("Dejan", {operatorId(205)});
        need(verdict.state == NameAvailability::Free && verdict.rowsRead == 229, "its own row is never a conflict");
        verdict = ranking.check("Robert", {operatorId(4)});
        need(verdict.state == NameAvailability::Free, "its own row label is never a conflict");
    }
    {
        Ranking ranking;
        ranking.total = 3;
        ranking.pageError = "Leaderboard snapshot or pagination changed; refresh the ranking.";
        auto verdict = ranking.check("Wizz_31");
        need(verdict.state == NameAvailability::Unknown && verdict.detail == ranking.pageError, "an unreadable ranking: nothing is known");
        ranking.pageError.clear();
        ranking.nameError = "Current operator names are unavailable";
        verdict = ranking.check("Wizz_31");
        need(verdict.state == NameAvailability::Unknown && verdict.detail == ranking.nameError, "unreadable names: nothing is known");
    }
    {
        // The stated limit: beyond 500 ranked rows the check stops and says it is not complete.
        Ranking ranking;
        ranking.total = 1200;
        ranking.shown.insert(900, "Wizz_31");
        ranking.shown.insert(499, "Edge");
        auto verdict = ranking.check("Wizz_31");
        need(verdict.state == NameAvailability::Free && !verdict.complete && verdict.rowsRead == 500 && ranking.pagesRead == 5,
             "a name beyond the bound is not seen, and the verdict says the reading was not complete");
        verdict = ranking.check("Edge");
        need(verdict.state == NameAvailability::Taken, "the last row within the bound is still compared");
    }
    {
        social::PublicNameAvailability unusable(identity, {}, {});
        social::NameVerdict verdict;
        unusable.check("Wizz_31", {}, [&](social::NameVerdict value) { verdict = value; });
        need(verdict.state == NameAvailability::Unknown, "without a ranking to read, nothing is known");
    }
}

// The Social operations of a Light gateway, as in light_public_name_test.cpp.
struct Gateway {
    QString wallet = "0014" + QString(40, 'b'), address = "tpgn1example", state = "unlinked", certificate;
    int height = 86, submits{}, signatures{};

    QString blockAt(int at) const { return at == 0 ? genesis : QString::number(at).rightJustified(63, '0') + '0'; }
    void rpc(QString method, QJsonArray args, std::function<void(QJsonValue, QString)> done)
    {
        if (method == "getsocialdisplaylinks") {
            QJsonObject row{{"social_script", wallet}, {"complete", true}, {"state", state}};
            if (state != "unlinked") { row.insert("certificate_id", certificate); row.insert("display_name", "Wizz_31"); }
            done(QJsonObject{{"schema", "PGN_SOCIAL_CURRENT_DISPLAY_1"}, {"genesis", genesis}, {"current_display_only", true},
                             {"permissions_granted", false}, {"results", QJsonArray{row}}}, {});
        } else if (method == "getblockhash") {
            const auto at = args.at(0).toInt(-1);
            if (at >= 0 && at <= height) done(blockAt(at), {});
            else done({}, "Block height out of range");
        } else if (method == "getpgnparticipants") {
            done(QJsonObject{{"genesis", genesis}, {"bestblockhash", blockAt(height)}, {"height", height}, {"participants", QJsonArray{}}}, {});
        } else if (method == "submitsocialdisplaylink") {
            ++submits;
            social::NameLinkPacket packet;
            need(social::decodeNameLinkPacket(args.at(0).toString().toUtf8(), genesis, packet).isEmpty(), "valid certificate");
            state = "linked";
            certificate = packet.id;
            done(QJsonObject{{"schema", "PGN_SOCIAL_DISPLAY_SUBMIT_2"}, {"genesis", genesis}, {"event_id", packet.id},
                             {"permissions_granted", false}, {"state", "accepted_local"}}, {});
        } else done({}, "Unsupported Gold Social operation");
    }
    std::unique_ptr<app::LightPublicName> publisher(const QString& recovery)
    {
        return std::make_unique<app::LightPublicName>(
            [this](QString method, QJsonArray args, auto done) { rpc(method, args, std::move(done)); },
            [this](const QString& method, const QJsonArray& args, auto done) {
                if (method == "socialIdentity") { done(QJsonObject{{"address", address}, {"script", wallet}}, {}); return; }
                ++signatures;
                done(QJsonObject{{"signature", args.at(1) == "operator" ? "b3BlcmF0b3I=" : "c29jaWFs"}}, {});
            }, app::LightPublicName::SignProfile{}, social::Identity{genesis, wallet}, recovery, nullptr);
    }
};

// The whole path of a Light Miner: agreement saved, name checked, then sent or not.
void beforeSending(const QString& folder)
{
    using social::NameAvailability;
    const QString file = folder + "/settings.ini";
    const auto agree = [&](const QString& name) {
        QSettings settings(file, QSettings::IniFormat);
        need(ui::savePublicProfileDraft(settings, name) && ui::confirmSavedSocialProfile(settings, name), "the user agreed to publish");
    };
    const auto confirmed = [&] {
        const QSettings settings(file, QSettings::IniFormat);
        return ui::confirmedSocialProfileName(settings);
    };
    const auto run = [&](const char* label, NameAvailability answer, int& asked, QString& takenName, QString& lastDetail,
                         QSet<QString>& ownIds) {
        Gateway gateway;
        auto name = gateway.publisher(folder + "/" + label + ".json");
        name->nameAvailability = [&, answer](QString, QSet<QString> own, std::function<void(social::NameVerdict)> done) {
            ++asked;
            ownIds = own;
            done({answer, answer == NameAvailability::Unknown ? QStringLiteral("node not ready") : QString{}, 3, true});
        };
        name->nameTaken = [&](QString taken) {
            takenName = taken;
            QSettings settings(file, QSettings::IniFormat);
            ui::refusePublicNameAsTaken(settings, taken);
        };
        name->changed = [&](QString, QString detail) { if (!detail.isEmpty()) lastDetail = detail; };
        name->ensure(confirmed());
        spin(150);
        return gateway.submits;
    };

    int asked = 0;
    QString taken, detail;
    QSet<QString> own;
    agree("Wizz_31");
    need(run("free", NameAvailability::Free, asked, taken, detail, own) == 1 && asked == 1 && taken.isEmpty() && confirmed() == "Wizz_31",
         "a free name is sent, after exactly one check");
    need(own.contains(social::linkHash(QByteArray::fromHex(identity.subject.toLatin1()))) &&
         own.contains(social::activityProfileId(identity.subject)), "the check is told which rows are this miner's own");

    asked = 0;
    need(run("unknown", NameAvailability::Unknown, asked, taken, detail, own) == 0 && asked == 1 && taken.isEmpty() &&
         confirmed() == "Wizz_31" && detail.startsWith(social::publicNameUncheckedReason) && detail.contains("node not ready"),
         "without a check nothing is sent, and the agreement waits for the next try");

    asked = 0;
    detail.clear();
    need(run("taken", NameAvailability::Taken, asked, taken, detail, own) == 0, "a name shown by another miner is not sent");
    need(asked == 1, "it was checked once");
    need(taken == "Wizz_31", "the refusal names the name");
    if (detail != social::publicNameTakenReason) std::cerr << "detail: " << detail.toStdString() << std::endl;
    need(detail == social::publicNameTakenReason, "and the reason is said in words");
    {
        const QSettings settings(file, QSettings::IniFormat);
        need(confirmed().isEmpty() && ui::publicNameTaken(settings) && ui::publicNameOnlySaved(settings) &&
             settings.value("public/profileName").toString() == "Wizz_31",
             "the agreement is withdrawn; the name stays on this computer, marked as taken");
    }
    {
        // Choosing another name clears the notice; agreeing again asks the network again.
        QSettings settings(file, QSettings::IniFormat);
        need(ui::savePublicProfileDraft(settings, "Wizz_32") && !ui::publicNameTaken(settings), "another name is not marked as taken");
        need(ui::savePublicProfileDraft(settings, "Wizz_31") && ui::publicNameTaken(settings), "the refused name still is");
        need(ui::confirmSavedSocialProfile(settings, "Wizz_31") && !ui::publicNameTaken(settings), "a new agreement forgets the refusal");
    }
    {
        // Without a check wired in, the publication behaves as before.
        Gateway gateway;
        auto name = gateway.publisher(folder + "/unguarded.json");
        name->ensure("Wizz_31");
        spin(150);
        need(gateway.submits == 1, "no check configured: unchanged behaviour");
    }
}

}  // namespace

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    QTemporaryDir folder;
    need(folder.isValid(), "isolated directory");
    keys();
    verdicts();
    beforeSending(folder.path());
    std::cout << "name availability: " << checks << " checks passed\n";
    return 0;
}
