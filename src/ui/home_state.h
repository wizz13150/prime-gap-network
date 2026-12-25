#pragma once

#include <QDateTime>
#include <QString>
#include <QtGlobal>
#include <memory>
#include <optional>
#include <vector>

namespace pgn::ui {

enum class HomeMode { Auto, Mining, FullNode };
enum class HomePeriod { Today, Yesterday, AllTime };
enum class HomeKind { Block, Gold, Rosette, Audit, Payment, VerifiedWork, Announcement };
enum class HomeTier { Gold, Silver, Bronze, Rust };
enum class HomeDestination { Mining, Wallet, Send, Receive, Network, Notice, Ticket, Block, Payment, Headline, Updates };

struct HomePoint {
    QDateTime time;
    std::optional<double> value;
};
using HomeSeries = std::shared_ptr<const std::vector<HomePoint>>;

struct HomeNotice {
    QString text;
    std::optional<QString> source;
    QDateTime time;
    std::optional<QString> link, linkLabel;
};

struct HomeTotals {
    std::optional<quint64> ranges, workers, miners, bestGap, personalRanges, personalGap;
    std::optional<double> personalShare, bestMerit, personalMerit; // Share is a fraction.
    std::optional<qint64> issued, earned;                           // Amounts in atomic units.
};

struct HomeMining {
    std::optional<bool> active;
    std::optional<QString> device, ticket, stage, firstAudit, secondAudit;
    std::optional<double> progress; // Fraction of this cycle.
    std::optional<quint64> etaSeconds, bestGap;
    std::optional<bool> gold;
    std::optional<HomeTier> rosette;
};

struct HomeNode {
    std::optional<quint64> blocksVerified, proofsChecked, lightServed, peers;
    std::optional<QString> extraCorpus, chain, sync, updates, load;
    std::optional<quint64> height, blockAgeSeconds;
    std::optional<double> difficulty;
    QDateTime blockTime;
};

// Each record describes an already verified chain fact. The caller sets the
// comparison flags only with the corresponding history and evidence.
struct HomeFact {
    HomeKind kind{HomeKind::Block};
    QString id;
    QDateTime time;
    std::optional<QString> actor, ticket;
    std::optional<quint64> block, gap;
    std::optional<double> merit;
    std::optional<HomeTier> tier;
    std::optional<qint64> amount; // Atomic units.
    std::optional<bool> personal, firstGold, meritRecord;
};
using HomeFacts = std::shared_ptr<const std::vector<HomeFact>>;

struct HomeWallet {
    std::optional<qint64> balance, todayChange, immature; // Atomic units.
    std::optional<QString> address, unit;
    HomeSeries history; // Values in whole currency units for the shared chart.
    HomeFacts payments; // Newest first.
    bool amountsHidden{};
};

struct HomeState {
    QDateTime readAt; // Invalid if the source did not provide a reading time.
    std::optional<HomePeriod> period;
    QDate periodDay; // The selected UTC day, when the caller provides it.
    std::optional<HomeNotice> notice;
    HomeTotals totals;
    HomeMining mining;
    HomeNode node;
    HomeWallet wallet;
    HomeSeries settledTickets;
    HomeFacts chainNews; // Newest first. Null means unknown; empty means known empty.
    bool chainNewsCoversToday{}; // The supplied facts cover the whole UTC day through readAt.
};

struct HomeEvent {
    quint64 serial{}; // Increasing within the feed, including across reads.
    HomeKind kind{};
};
}
