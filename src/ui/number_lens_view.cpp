#include "ui/number_lens_view.h"
#include "ui/screenless.h"

#include <QWidget>
#if defined(Q_OS_WIN) || defined(PGN_LINUX_NUMBER_LENS)
#include "science/gap_extremes_json.h"
#include "science/order_nulls_json.h"
#include "science/table_nulls_json.h"
#include "science/lag_nulls_json.h"
#include "science/span_nulls_json.h"
#include "science/close_gaps.h"
#include "science/gap_counts.h"
#include "science/gap_lengths_json.h"
#include <array>
#include "science/jumping_champions_json.h"
#include "science/residue_maps_json.h"
#include "science/merit_series_json.h"
#include "science/quints.h"
#include "science/confidence_json.h"
#include "science/consecutive_gaps_json.h"
#include "science/gap_spacing_json.h"
#include "science/rhythms_json.h"
#include "science/shapes_json.h"
#include "science/spirals_json.h"
#include "science/your_gaps_json.h"
#include "science/delay_nulls_json.h"
#include "science/own_reports.h"
#include "science/published_gaps_json.h"
#include "ui/number_lens_bridge.h"
#include "ui/node_presence.h"
#include "ui/xlsx_file.h"
#include "wallet/disclosed_reports.h"
#include "wallet/revealed_corpus.h"

#include <QColor>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHash>
#include <QJsonDocument>
#include <QLocale>
#include <QPointer>
#include <QProcess>
#include <QSet>
#include <QSettings>
#include <QtConcurrent/QtConcurrentRun>
#include <QPromise>
#include <QStandardPaths>
#include <QUrl>
#include <QVBoxLayout>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <utility>

namespace pgn::ui {
namespace {
// The page used to start at the first click on the tab, which left it empty for one to three seconds at every launch
// (Alex, 20 Dec 2026). It now gets ready behind the window, once the first tab has had its turn.
constexpr int WarmUpMs = 8000;

// Everything the page asks of Horizon, whichever embedded browser shows it.
class LensHost : public QWidget {
public:
    LensHost(NumberLensSources sources, QWidget* parent) : QWidget(parent), sources_(std::move(sources)) {
        setObjectName("pgn-number-lens-views");
        connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
            science::extremes::stopping = true;
            *countsStop_ = true;  // what was counted so far is kept
            for (const auto& run : std::as_const(exportRuns_)) run->stop = true;  // a file not finished leaves nothing
        });
    }

    // The extra corpus. Its page belongs to the program, not to the browser: it stands over the views, right of the menu.
    void setCorpus(QWidget* page) {
        corpusPage_ = page;
        page->setParent(this);
#ifdef Q_OS_WIN
        // Above the window of the embedded browser. Elsewhere the browser draws in the window of Horizon, and a native page
        // would make every widget around it native too: GNOME then gave the content of Horizon a second title bar.
        page->setAttribute(Qt::WA_NativeWindow);
#endif
        page->hide();
        stage_->installEventFilter(this);
        tellCorpus();
    }
    void setCorpusState(const QString& state) {
        if (std::exchange(corpusState_, state) != state) tellCorpus();
    }
    void setLinkedCorpora(const std::vector<LinkedCorpus>& computers) {
        if (linkedCorpora_ == computers) return;
        linkedCorpora_ = computers;
        tellCorpus();
    }
    void openCorpus() {
        corpusAsked_ = true;
        tellCorpus();
    }

protected:
    QWidget* stage_{};  // what shows the page

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == stage_ && (event->type() == QEvent::Resize || event->type() == QEvent::Move)) placeCorpus();
        return QWidget::eventFilter(watched, event);
    }
    void tellCorpus() {
        if (!ready_ || !corpusPage_) return;
        present({{"channel", "extra-corpus"}, {"state", corpusState_}, {"linked", linkedRows()}, {"open", std::exchange(corpusAsked_, false)}});
    }
    QJsonArray linkedRows() const {
        QJsonArray rows;
        const auto count = [](const std::optional<std::uint64_t>& value) { return value ? QJsonValue(qint64(*value)) : QJsonValue(); };
        for (const auto& computer : linkedCorpora_)
            if (!computer.state.isEmpty()) rows.append(QJsonObject{{"name", computer.name}, {"state", computer.said()}, {"lists", count(computer.lists)}, {"audited", count(computer.audited)}});
        return rows;
    }
    void tellIdentity() {
        if (!sources_.identity) return;
        sources_.identity([owner = QPointer<LensHost>(this)](QJsonObject reading) {
            if (!owner) return;
            owner->identityRead_ = true;
            if (!reading.isEmpty()) {
                QSet<QString> tickets;
                QSet<int> golds;
                for (const auto& number : reading.value("tickets").toArray()) tickets.insert(QString::number(number.toInteger()));
                for (const auto& height : reading.value("blocks").toArray()) golds.insert(height.toInt());
                if (owner->tickets_ != tickets || owner->golds_ != golds) ++owner->identityRevision_;
                owner->tickets_ = std::move(tickets);
                owner->golds_ = std::move(golds);
                reading.insert("channel", "identity");
                reading.insert("revision", owner->identityRevision_);
                owner->present(reading);
            }
            owner->sendOwnTickets();
            owner->analyseMine();
        });
    }
    // edge: where the menu ends, as a share of the width of the page. Nothing when the page of the extra corpus is closed.
    void showCorpus(double edge) {
        corpusEdge_ = edge;
        placeCorpus();
        if (corpusPage_) corpusPage_->setVisible(edge > 0);
    }
    void placeCorpus() {
        if (!corpusPage_ || corpusEdge_ <= 0) return;
        corpusPage_->setGeometry(stage_->geometry().adjusted(qRound(stage_->width() * corpusEdge_), 0, 0, 0));
        corpusPage_->raise();
    }

    virtual void present(const QJsonObject& packet) = 0;
    virtual QByteArray pageBytes() const = 0;
    bool shownOnce_{};  // before that, the page is prepared out of sight and answered

    void pageReady() {
        ready_ = true;
        ticketsWanted_ = false;  // a page that opens again asks again
        present({{"channel", "host"}, {"role", sources_.fullNode ? "full_node" : "light_miner"},
                 {"genesis", sources_.genesis}});
        presentCorpus();
        tellCorpus();
        refresh();
        refreshDisclosures();
        if (std::exchange(extremesWanted_, false)) refreshExtremes(false);
    }
    // A page out of sight still asks: its questions wait until the tab is back. A file asked just before the tab was left is
    // answered at once, so that the page does not say that nothing came: its dialog opens at the return. A cancel never waits.
    void receive(const QJsonObject& message) {
        const auto event = message.value("event").toString();
        if (isVisible() || !shownOnce_ || event == "export-cancel") return handle(message);
        const bool first = message.value("first").toBool() || !message.contains("rows");
        switch (hidden_.keep(message)) {
        case number_lens::HiddenQuestions::Kept::Yes:
            if (first && number_lens::HiddenQuestions::file(event)) present(about(askOf(message), "naming"));
            break;
        case number_lens::HiddenQuestions::Kept::Full: {
            const auto much = QStringLiteral("too much already waits for this tab to be back in front. Come back to it, then try again");
            if (number_lens::HiddenQuestions::file(event)) refuse(askOf(message), much);  // the request of this very part
            else if (event == "surprise") present({{"channel", "surprise"}, {"status", "failed"}, {"error", much}});
            break;
        }
        case number_lens::HiddenQuestions::Kept::Dropped: break;
        }
    }
    void shownAgain() {
        for (const auto& message : hidden_.take()) handle(message);
        if (ready_ && (!attempted_.isValid() || attempted_.hasExpired(20000))) refresh();
        if (ready_ && (!disclosed_.isValid() || disclosed_.hasExpired(60000))) refreshDisclosures();
    }

    void handle(const QJsonObject& message) {
        const auto event = message.value("event").toString();
        if (event == "refresh-atlas") refresh();
        else if (event == "viewport-atlas") focusAtlas(message.value("bin").toInt());
        else if (event == "refresh-disclosures") refreshDisclosures();
        else if (event == "quint") chooseQuint(message.value("id").toString());
        else if (event == "nulls-table") analyseTableNulls(message);
        else if (event == "nulls-lags") analyseLagNulls(message);
        else if (event == "nulls-span") analyseSpanNulls(message);
        else if (event == "nulls-delays") analyseDelayNulls(message);
        else if (event == "export") saveExport(askOf(message), message.value("held").toBool());
        else if (event == "export-cancel") cancelExport(message.value("op").toInteger());
        else if (event == "export-open") openExport(message.value("op").toInteger(), message.value("saved").toInt(-1), false);
        else if (event == "export-folder") openExport(message.value("op").toInteger(), message.value("saved").toInt(-1), true);
        else if (event == "extra-corpus") showCorpus(message.value("edge").toDouble());
        else if (event == "open-link") openLink(message.value("url").toString());
        else if (event == "corpus-build") buildCorpus();
        else if (event == "corpus-cancel") { if (corpus_) corpus_->cancel(); }
        else if (event == "corpus-delete") deleteCorpus();
        else if (event == "corpus-folder" && corpusAvailable()) QDesktopServices::openUrl(QUrl::fromLocalFile(sources_.corpusFolder));
        else if (event == "refresh-extremes") refreshExtremes(message.value("force").toBool());
        else if (event == "refresh-own") readOwnExtremes();
        else if (event == "own-first" || event == "own-next") turnOwnPage(event == "own-next");
        else if (event == "refresh-declared") readDeclared();
        else if (event == "gap-tickets") askTickets();
        else if (event == "close-gaps") askCloseGaps(message);
        else if (event == "gap-wanted") wantLists(message.value("tickets").toArray());
        else if (event == "champions") analyseChampions(message.value("ln_x").toDouble(std::nan("")));
        else if (event == "rhythms-sieve") analyseSieveRhythms();
        else if (event == "consecutive") analyseConsecutive(message.value("height").toString());
        else if (event == "spacing-sieve") analyseSieveSpacing();
        else if (event == "spirals") analyseSpirals(message.value("centre").toString());
        else if (event == "shapes-sieve") analyseSieveShapes();
        else if (event == "lineup") analyseLineup(message.value("kind").toString(), message.value("seed").toString());
        else if (event == "surprise" || event == "export-selection" || event == "export-findings") {
            const auto list = lists_.take(message);
            if (!list) return;  // more of it is coming
            const auto lost = QStringLiteral("a part of the list did not reach Horizon: try again");
            if (list->missing && event == "surprise") present({{"channel", "surprise"}, {"status", "failed"}, {"error", lost}});
            else if (list->missing) refuse(askOf(list->head), lost);
            else if (event == "surprise") present(science::surpriseFor(list->rows));
            else if (event == "export-selection") writeList(*list);
            else saveFindings(askOf(list->head), list->rows);
        }
    }

    // Extremes per ticket: read both sources, analyse each on a worker thread.
    void refreshExtremes(bool force) {
        // The page asks while it loads, before its host is ready: dropped, that request was never made again and the
        // published gaps stayed on "…" (23 Dec 2026).
        if (!ready_) extremesWanted_ = true;
        if (!ready_ || (!force && extremesAsked_.isValid() && !extremesAsked_.hasExpired(60000))) return;
        extremesAsked_.start();
        // An automatic refresh of another chart must not reset a local page.
        if (force || !ownPaged_) readOwnExtremes();
        readDeclared();
        readChainExtremes();
    }

    // Retained-list ceiling: what each report of this computer declares and keeps. Reports of the current chain only.
    void readDeclared() {
        if (declaredRead_ && declaredRead_->running()) return;
        if (sources_.minerState.isEmpty() || sources_.genesis.isEmpty()) {
            present(science::ownListPacket({}, sources_.genesis));
            return;
        }
        const auto genesis = sources_.genesis;
        const QPointer<LensHost> owner(this);
        declaredRead_ = science::OwnReportRead::start(sources_.minerState, genesis, {}, {}, {},
            [owner, genesis](science::OwnReportScan scan, QString error) {
                if (!owner) return;
                if (!error.isEmpty())
                    owner->present({{"channel", "declared"}, {"status", "unavailable"}, {"error", NodePresence::plain(error).left(300)}});
                else
                    owner->present(science::ownListPacket(scan, genesis));
            });
    }

    void presentExtremes(const QString& source, const QString& status, const QString& error = {}, QJsonObject extra = {}) {
        extra.insert("channel", "extremes");
        extra.insert("source", source);
        extra.insert("status", status);
        if (!error.isEmpty()) extra.insert("error", NodePresence::plain(error).left(300));
        present(extra);
        // Gaps already on screen stay there while the newest blocks are read (Alex, 23 Dec 2026).
        if (source == QStringLiteral("chain") && gapsShown_) return;
        // The gaps themselves come from the same read: their views wait and fail with it.
        extra.insert("channel", "published");
        present(extra);
    }

    // Null models that the page asks for: one job per view at a time, off the interface thread; a newer request
    // for the same view waits for it and replaces any older one still waiting. Only answers for the current
    // revealed reports are shown.
    struct NullSlot {
        bool busy = false;
        std::function<QJsonObject()> waiting;
    };
    void runNullJob(const QString& view, std::function<QJsonObject()> job) {
        auto& slot = nullJobs_[view];
        if (slot.busy) {
            slot.waiting = std::move(job);
            return;
        }
        slot.busy = true;
        auto* watcher = new QFutureWatcher<QJsonObject>(this);
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, view] {
            const auto packet = watcher->result();
            watcher->deleteLater();
            auto& done = nullJobs_[view];
            done.busy = false;
            if (packet.value("generation").toInt() == generation_) present(packet);
            if (done.waiting) runNullJob(view, std::exchange(done.waiting, {}));
        });
        watcher->setFuture(QtConcurrent::run(std::move(job)));
    }
    // Jumping champions: one exact sieve to 10^8 (about half a second), computed once off the interface thread and
    // kept; each request only adds the height of the tickets the page shows.
    void analyseChampions(double lnX) {
        championsHeight_ = lnX;
        if (!champions_.isEmpty()) {
            present(science::championsWithHeight(champions_, lnX));
            return;
        }
        if (championsBusy_) return;
        championsBusy_ = true;
        auto* watcher = new QFutureWatcher<QJsonObject>(this);
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
            champions_ = watcher->result();
            championsBusy_ = false;
            watcher->deleteLater();
            present(science::championsWithHeight(champions_, championsHeight_));
        });
        watcher->setFuture(QtConcurrent::run([] { return science::championsPacket(); }));
    }
    QJsonObject champions_;
    double championsHeight_ = 0;
    bool championsBusy_ = false;

    // Rhythms along a ticket on the exact sieve (no reports needed): computed once on request, then kept.
    void analyseSieveRhythms() {
        if (!sieveRhythms_.isEmpty()) {
            present(sieveRhythms_);
            return;
        }
        if (sieveRhythmsBusy_) return;
        sieveRhythmsBusy_ = true;
        present(QJsonObject{{"channel", "rhythms"}, {"source", "sieve"}, {"status", "loading"}});
        auto* watcher = new QFutureWatcher<QJsonObject>(this);
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
            sieveRhythms_ = watcher->result();
            sieveRhythmsBusy_ = false;
            watcher->deleteLater();
            present(sieveRhythms_);
        });
        watcher->setFuture(QtConcurrent::run([] { return science::rhythmsSievePacket(); }));
    }
    QJsonObject sieveRhythms_;
    bool sieveRhythmsBusy_ = false;

    // Gap after gap and Three gaps in a row: one window of the exact sieve per offered height, computed once on
    // request and kept.
    void analyseConsecutive(const QString& height) {
        if (!science::consecutiveHeight(height)) return present(science::consecutiveFor(height));  // says why
        if (consecutive_.contains(height)) {
            present(consecutive_.value(height));
            return;
        }
        if (consecutiveBusy_.contains(height)) return;
        consecutiveBusy_.insert(height);
        present(QJsonObject{{"channel", "consecutive"}, {"source", "sieve"}, {"height", height}, {"status", "loading"}});
        auto* watcher = new QFutureWatcher<QJsonObject>(this);
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, height] {
            consecutive_.insert(height, watcher->result());
            consecutiveBusy_.remove(height);
            watcher->deleteLater();
            present(consecutive_.value(height));
        });
        watcher->setFuture(QtConcurrent::run([height] { return science::consecutiveFor(height); }));
    }
    QHash<QString, QJsonObject> consecutive_;
    QSet<QString> consecutiveBusy_;

    // Spacing of large gaps on the exact sieve: computed once on request (well under a second), then kept.
    void analyseSieveSpacing() {
        if (!sieveSpacing_.isEmpty()) {
            present(sieveSpacing_);
            return;
        }
        if (sieveSpacingBusy_) return;
        sieveSpacingBusy_ = true;
        auto* watcher = new QFutureWatcher<QJsonObject>(this);
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
            sieveSpacing_ = watcher->result();
            sieveSpacingBusy_ = false;
            watcher->deleteLater();
            present(sieveSpacing_);
        });
        watcher->setFuture(QtConcurrent::run([] { return science::spacingSievePacket(); }));
    }
    QJsonObject sieveSpacing_;
    bool sieveSpacingBusy_ = false;

    // Ulam & Sacks spirals: one spiral per offered centre, computed once on request, then kept.
    void analyseSpirals(const QString& centre) {
        if (!science::spiralCentre(centre)) return present(science::spiralsFor(centre));  // says why
        if (spirals_.contains(centre)) {
            present(spirals_.value(centre));
            return;
        }
        if (spiralsBusy_.contains(centre)) return;
        spiralsBusy_.insert(centre);
        auto* watcher = new QFutureWatcher<QJsonObject>(this);
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, centre] {
            spirals_.insert(centre, watcher->result());
            spiralsBusy_.remove(centre);
            watcher->deleteLater();
            present(spirals_.value(centre));
        });
        watcher->setFuture(QtConcurrent::run([centre] { return science::spiralsFor(centre); }));
    }
    QHash<QString, QJsonObject> spirals_;
    QSet<QString> spiralsBusy_;

    // Map of tickets and Persistence diagram on real tickets of the exact sieve: computed once on request, then kept.
    void analyseSieveShapes() {
        if (!sieveShapes_.isEmpty()) {
            present(sieveShapes_);
            return;
        }
        if (sieveShapesBusy_) return;
        sieveShapesBusy_ = true;
        auto* watcher = new QFutureWatcher<QJsonObject>(this);
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
            sieveShapes_ = watcher->result();
            sieveShapesBusy_ = false;
            watcher->deleteLater();
            present(sieveShapes_);
        });
        watcher->setFuture(QtConcurrent::run([] { return science::shapesSievePacket(); }));
    }
    QJsonObject sieveShapes_;
    bool sieveShapesBusy_ = false;

    // Spot the real data: a line-up of nine pictures, the real one placed by the page's random seed (under a second).
    void analyseLineup(const QString& kind, const QString& seed) {
        auto* watcher = new QFutureWatcher<QJsonObject>(this);
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
            present(watcher->result());
            watcher->deleteLater();
        });
        watcher->setFuture(QtConcurrent::run([kind, seed] { return science::lineupFor(kind, seed); }));
    }

    // Distribution matrix: the page sends the table it draws.
    void analyseTableNulls(const QJsonObject& message) {
        auto request = science::tableRequest(message);
        if (!request || request->generation != generation_) return;
        runNullJob(QStringLiteral("matrix-live"), [request = std::move(*request)] { return science::tableNullPacket(request); });
    }
    // Recurrence fingerprint: the page sends the revealed / not revealed positions it draws.
    void analyseLagNulls(const QJsonObject& message) {
        auto request = science::lagRequest(message);
        if (!request || request->generation != generation_) return;
        runNullJob(QStringLiteral("fingerprint-live"), [request = std::move(*request)] { return science::lagNullPacket(request); });
    }

    // Disclosure span: the page sends what it measures in ticket widths.
    void analyseSpanNulls(const QJsonObject& message) {
        auto request = science::spanRequest(message);
        if (!request || request->generation != generation_) return;
        runNullJob(QStringLiteral("disclosure-span"), [request = *request] { return science::spanNullPacket(request); });
    }

    // Disclosure delays: of the reports the page shows, which are those held here.
    void analyseDelayNulls(const QJsonObject& message) {
        auto request = science::delayRequest(message);
        if (!request || request->generation != generation_) return;
        runNullJob(QStringLiteral("delays"), [request = std::move(*request), snapshot = science::quints::once(shownReports())] {
            return science::delayNullPacket(request, science::settledDelays(snapshot));
        });
    }

    // Numerical and chain order against chance: 999 worlds with the same blocks in a random order.
    void analyseOrderNulls(QJsonObject snapshot, int generation) {
        auto* watcher = new QFutureWatcher<QJsonObject>(this);
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, generation] {
            if (generation == generation_) present(watcher->result());
            watcher->deleteLater();
        });
        watcher->setFuture(QtConcurrent::run([snapshot = std::move(snapshot), generation] {
            return science::orderNullPacket(snapshot, generation);
        }));
    }

    // Extremes per ticket and, from the same gaps, the Gap length histogram, the Residue maps, Merit over your
    // tickets and Your gaps at a glance (study of 9 Dec 2026, step 9), and Spacing of large gaps (step 11); from the
    // reports' 100 counts, Rhythms along a ticket (step 10); the Map of tickets and the Persistence diagram (step 12).
    // The comparisons of the chain change only with its blocks and its revealed tickets. The same ones are shown again as
    // they were; they used to be computed anew at every reading.
    void analyseChain(const science::PublishedGapSnapshot& snapshot) {
        analyseMine();
        const auto key = snapshot.tip + QLatin1Char('|') + QString::number(snapshot_.value("rows").toArray().size()) + QLatin1Char('|') + quint_;
        if (key == chainKey_) {
            for (const auto& packet : chainPackets_) present(packet);
            return;  // those still being computed arrive by themselves
        }
        chainKey_ = key;
        chainPackets_.clear();
        // Sorting every published gap by ticket grows with the chain: beside the window, like the comparisons themselves.
        prepareExtremes(QStringLiteral("chain"), [whole = snapshot, reports = snapshot_, part = science::quints::partOf(quint_)] {
            const auto snapshot = science::quints::only(whole, part);
            const auto revealed = science::quints::only(reports, part);
            QStringList starts;
            for (const auto& row : revealed.value("rows").toArray()) starts.append(row.toObject().value("start").toString());
            return science::chainExtremeInput(snapshot, revealed.value("range_origin").toString(), revealed.value("ticket_width").toString(), starts);
        });
    }
    // Your gaps and the merit of your ranges, from what the chain published of this person: every computer together, so a
    // computer that mines nothing shows them too. No range is left out for being recent: a record counts at once.
    void analyseMine() {
        if (shownGaps_.height == 0 || snapshot_.isEmpty()) return;
        if (!tickets_) {
            if (!identityRead_) return;
            for (const auto* channel : {"glance", "merits"})
                present({{"channel", channel}, {"source", "mine"}, {"status", "unavailable"}, {"error", "This computer does not know your mining address yet."}});
            return;
        }
        const auto key = shownGaps_.tip + QLatin1Char('|') + QString::number(identityRevision_) + QLatin1Char('|') + quint_;
        if (key == std::exchange(mineKey_, key)) {
            for (const auto& packet : minePackets_) present(packet);
            return;  // those still being computed arrive by themselves
        }
        minePackets_.clear();
        auto* ready = new QFutureWatcher<QList<QJsonObject>>(this);
        connect(ready, &QFutureWatcherBase::finished, this, [this, ready, key] {
            ready->deleteLater();
            if (key != mineKey_) return;  // a newer block is being read
            minePackets_ = ready->result();
            for (const auto& packet : minePackets_) present(packet);
        });
        ready->setFuture(QtConcurrent::run([gaps = shownGaps_, tickets = *tickets_, golds = golds_,
                                            origin = snapshot_.value("range_origin").toString(), width = snapshot_.value("ticket_width").toString()] {
            const auto input = science::chainExtremeInput(science::publishedBy(gaps, origin, width, tickets, golds), origin, width, {}, 0);
            return QList<QJsonObject>{science::glanceFor("mine", input), science::meritsFor("mine", input)};
        }));
    }
    void prepareExtremes(const QString& source, std::function<science::ExtremeInput()> make) {
        if (source == QStringLiteral("own")) ownJobs_ = 1;  // no other page is read meanwhile
        auto* ready = new QFutureWatcher<science::ExtremeInput>(this);
        connect(ready, &QFutureWatcherBase::finished, this, [this, ready, source, key = chainKey_] {
            ready->deleteLater();
            if (source == QStringLiteral("chain") && key != chainKey_) return;  // a newer block is being compared
            analyseExtremes(source, ready->future().takeResult());
        });
        ready->setFuture(QtConcurrent::run(std::move(make)));
    }
    void presentAnalysis(const QString& source, const QString& key, const QJsonObject& packet) {
        if (source == QStringLiteral("chain")) {
            if (key != chainKey_) return;  // a newer block is being compared
            chainPackets_.append(packet);
        }
        present(packet);
    }

    void analyseExtremes(const QString& source, science::ExtremeInput input) {
        const auto key = chainKey_;
        // Keep only one local page in flight until all three groups of
        // charts have been replaced. Published-chain jobs are independent.
        const auto finished = [this, local = source == QStringLiteral("own")] {
            if (!local || --ownJobs_ > 0 || !ownAsked_) return;
            readOwnExtremes(*std::exchange(ownAsked_, std::nullopt));
        };
        if (source == QStringLiteral("own")) ownJobs_ = 3;
        // The shapes take a few seconds (a map, and a diagram per world): their own job too.
        auto* shapes = new QFutureWatcher<QJsonObject>(this);
        connect(shapes, &QFutureWatcherBase::finished, this, [this, shapes, finished, source, key] {
            presentAnalysis(source, key, shapes->result());
            shapes->deleteLater();
            finished();
        });
        shapes->setFuture(QtConcurrent::run([source, tickets = input.tickets, topLowers = input.topLowers, lnX = input.lnX, width = input.width,
                                             counts = input.counts, error = input.error] {
            science::ExtremeInput only;
            only.tickets = tickets;
            only.topLowers = topLowers;  // what names each range of the map by its number on the chain
            only.lnX = lnX;
            only.width = width;
            only.counts = counts;
            only.error = error;
            return science::shapesFor(source, only);
        }));
        // The rhythms take a few seconds (a thousand shuffled worlds): their own job, so the others do not wait.
        auto* rhythms = new QFutureWatcher<QJsonObject>(this);
        connect(rhythms, &QFutureWatcherBase::finished, this, [this, rhythms, finished, source, key] {
            presentAnalysis(source, key, rhythms->result());
            rhythms->deleteLater();
            finished();
        });
        rhythms->setFuture(QtConcurrent::run([source, positional = std::move(input.positional), wheel = std::move(input.positionalWheel),
                                              counts = input.counts, error = input.error] {
            science::ExtremeInput only;
            only.positional = positional;
            only.positionalWheel = wheel;
            only.counts = counts;
            only.error = error;
            return science::rhythmsFor(source, only);
        }));
        using Packets = std::array<QJsonObject, 6>;
        auto* watcher = new QFutureWatcher<Packets>(this);
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, finished, source, key] {
            for (const auto& packet : watcher->result()) presentAnalysis(source, key, packet);
            watcher->deleteLater();
            finished();
        });
        watcher->setFuture(QtConcurrent::run([source, input = std::move(input)] {
            return Packets{science::extremesFor(source, input), science::lengthsFor(source, input), science::residuesFor(source, input),
                           science::meritsFor(source, input), science::glanceFor(source, input), science::spacingFor(source, input)};
        }));
    }

    // Asked from the page while the charts of the last reading are still being computed: done right after them.
    void turnOwnPage(bool resume) {
        if (ownJobs_ || (ownRead_ && ownRead_->running())) ownAsked_ = resume;
        else readOwnExtremes(resume);
    }

    void readOwnExtremes(bool resume = false) {
        if (sources_.minerState.isEmpty() || sources_.genesis.isEmpty()) {
            presentExtremes("own", "unavailable", "This computer has no miner folder for the current chain.");
            return;
        }
        if (ownJobs_ || (ownRead_ && ownRead_->running()) || (resume && !ownCursor_)) return;
        science::OwnReportPolicy policy;
        if (resume) policy.resume = std::move(ownCursor_);
        else ownCursor_.reset();
        presentExtremes("own", "loading");
        presentReading("own", true);
        const QPointer<LensHost> owner(this);
        // No lookup: the report bodies are read here and never leave this machine.
        ownRead_ = science::OwnReportRead::start(sources_.minerState, sources_.genesis, policy, {}, {},
            [owner](science::OwnReportScan scan, QString error) {
                if (!owner) return;
                owner->presentReading("own", false);
                owner->ownCursor_ = scan.next;
                owner->ownPaged_ = scan.page > 1 || bool(owner->ownCursor_);
                if (!error.isEmpty()) {
                    owner->ownAsked_.reset();
                    owner->presentExtremes("own", "unavailable", error);
                    return;
                }
                for (const auto& packet : science::ownGapPackets(scan, ++owner->gapGeneration_)) owner->present(packet);
                const auto nothing = owner->ownPaged_ && scan.reports.isEmpty() ? tr("This page has no readable local reports.") : QString{};
                scan.next.reset();  // the cursor is used once, by the next page
                owner->ownScan_ = std::move(scan);
                owner->prepareExtremes(QStringLiteral("own"), [scan = owner->ownScan_, nothing] {
                    auto input = science::ownExtremeInput(scan);
                    if (!nothing.isEmpty()) input.error = nothing;
                    return input;
                });
            });
    }

    // What is being read, for the Refresh keys of the page: the figures on screen stay there meanwhile, so nothing else
    // says that newer blocks are on their way (Alex, 23 Dec 2026: an export stopped 22 blocks short, unseen).
    void presentReading(const QString& what, bool busy, int read = 0, int total = 0) {
        present({{"channel", "reading"}, {"what", what}, {"busy", busy}, {"read", read}, {"total", total}});
        const auto family = what == "gaps" ? QStringLiteral("published-") : QStringLiteral("disclosures-");
        if (busy && total && (what == "gaps" || what == "reports"))
            for (const auto& ask : std::as_const(exportsWaiting_))
                if (ask.key.startsWith(family)) present(about(ask, "reading", {{"done", read}, {"total", total}}));
    }

    // Rows by the thousand: their packets are built on a worker thread, then leave one per turn of the event loop, so the
    // window keeps answering. A newer reading of the same kind replaces what is left of the older one; next comes last.
    void presentRows(const QString& kind, std::function<QList<QJsonObject>()> build, std::function<void()> next = {}) {
        const int turn = ++rowTurns_[kind];
        auto* watcher = new QFutureWatcher<QList<QJsonObject>>(this);
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, kind, turn, next = std::move(next)] {
            sendRows(kind, turn, watcher->result(), 0, next);
            watcher->deleteLater();
        });
        watcher->setFuture(QtConcurrent::run(std::move(build)));
    }
    void sendRows(const QString& kind, int turn, const QList<QJsonObject>& packets, qsizetype at, const std::function<void()>& next) {
        if (turn != rowTurns_[kind]) return;
        if (at == packets.size()) {
            if (next) next();
            return;
        }
        present(packets[at]);
        QTimer::singleShot(0, this, [this, kind, turn, packets, at, next] { sendRows(kind, turn, packets, at + 1, next); });
    }

    void presentGaps(const science::PublishedGapSnapshot& whole, std::function<void()> next = {}) {
        gapsShown_ = true;
        wholeGaps_ = whole;
        const auto snapshot = science::quints::only(whole, science::quints::partOf(quint_));
        shownGaps_ = snapshot;
        presentRows(QStringLiteral("gaps"), [snapshot, generation = ++gapGeneration_] {
            return science::publishedGapPackets(snapshot, generation);
        }, std::move(next));
    }

    // Every chart on the same quint, or on the whole chain again: what was read stays, only the part shown changes.
    QJsonObject shownReports() const { return science::quints::only(snapshot_, science::quints::partOf(quint_)); }
    void chooseQuint(const QString& id) {
        const auto chosen = science::quints::partOf(id) ? id : QString();
        if (chosen == quint_) return;
        quint_ = chosen;
        if (snapshot_.isEmpty()) return;  // applied when the reports arrive
        presentReports();
        if (wholeGaps_.height) presentGaps(wholeGaps_, [owner = QPointer<LensHost>(this)] {
            if (owner) owner->analyseChain(owner->wholeGaps_);
        });
    }
    void presentReports() {
        present({{"channel", "quints"}, {"chosen", quint_}, {"list", science::quints::listOf(snapshot_)}});
        const QPointer<LensHost> owner(this);
        const auto snapshot = science::quints::once(shownReports());
        const int generation = ++generation_;
        presentRows(QStringLiteral("reports"), [snapshot, generation] { return wallet::disclosurePackets(snapshot, generation); },
                    [owner, snapshot, generation] { if (owner) owner->analyseOrderNulls(snapshot, generation); });
    }

    // The gaps read by an earlier start show at once; only the blocks found since are asked of the node.
    void openGapIndex() {
        if (gapIndex_) return;
        gapIndex_ = science::PublishedGapIndex::create(sources_.genesis, sources_.blocks, {}, sources_.gapFile);
        const QPointer<LensHost> owner(this);
        gapIndex_->onKept = [owner](science::PublishedGapSnapshot kept) {
            if (owner) owner->presentGaps(kept);
        };
        gapIndex_->open();
    }

    void readChainExtremes() {
        if (!sources_.fullNode || !sources_.blocks.tip) {
            presentExtremes("chain", "unavailable", "Published gaps are read from the blocks of your own full node.");
            return;
        }
        openGapIndex();
        if (snapshot_.isEmpty()) {  // the ticket grid comes with the revealed reports
            chainWaiting_ = true;
            presentExtremes("chain", "loading");
            refreshDisclosures();
            return;
        }
        if (gapIndex_->running()) return;
        if (!std::exchange(gapsAgain_, false)) presentExtremes("chain", "loading");
        presentReading("gaps", true);
        const QPointer<LensHost> owner(this);
        gapIndex_->refresh(
            [owner](int read, int total) {
                if (!owner) return;
                owner->presentReading("gaps", true, read, total);
                owner->presentExtremes("chain", "loading", {}, {{"read", read}, {"total", total}});
            },
            [owner](science::PublishedGapSnapshot snapshot, QString error) {
                if (!owner) return;
                owner->presentReading("gaps", false);
                owner->releaseExports("published-", NodePresence::plain(error));
                if (!error.isEmpty()) {
                    owner->presentExtremes("chain", "unavailable", NodePresence::plain(error));
                    // The blocks read before the node fell silent, or those a reorganisation left, are shown.
                    if (snapshot.height && snapshot.tip != owner->wholeGaps_.tip) owner->presentGaps(snapshot);
                    owner->askAgain(owner->gapsAgain_, owner->gapsTimer_, &LensHost::readChainExtremes, 10000);
                    return;
                }
                owner->tellIdentity();  // whose the gaps of the new blocks are
                owner->presentGaps(snapshot, [owner, snapshot] { if (owner) owner->analyseChain(snapshot); });
            });
    }

    // A page prepared while the node still starts gets no answer (23 Dec 2026: "Not connected" for minutes). It asks
    // again until it is answered, and keeps what it shows meanwhile.
    void askAgain(bool& again, QTimer& timer, void (LensHost::*read)(), int after = 3000) {
        again = true;  // the next read shows no "loading"
        if (timer.isActive()) return;
        timer.setSingleShot(true);
        timer.callOnTimeout(this, [this, read] { (this->*read)(); }, Qt::SingleShotConnection);
        timer.start(sources_.fullNode ? after : 15000);
    }

    // The ticket registry over the range the network has explored. The whole domain names that range, then a second read
    // cuts it in bins of whole tickets. The page may then look inside one bin.
    void refresh() {
        if (!ready_ || busy_ || (attempted_.isValid() && !attempted_.hasExpired(1500))) return;
        attempted_.start();
        busy_ = true;
        tellIdentity();
        if (!std::exchange(atlasAgain_, false)) present({{"status", "loading"}});
        presentReading("registry", true);
        const QPointer<LensHost> owner(this);
        sources_.atlas({}, {}, 256, [owner](QJsonObject whole, QString error) {
            if (!owner) return;
            if (!error.isEmpty() || whole.value("schema") != "PGN_TICKET_ATLAS_V1") {
                owner->busy_ = false;
                owner->presentReading("registry", false);
                if (error.isEmpty()) error = QStringLiteral("Verified ticket registry unavailable");
                owner->present({{"status", "unavailable"}, {"error", NodePresence::plain(error).left(300)}});
                owner->askAgain(owner->atlasAgain_, owner->atlasTimer_, &LensHost::refresh);
                return;
            }
            const auto start = whole.value("observed_start").toString(), end = whole.value("observed_end").toString();
            const int bins = atlasBins(start, end, whole.value("ticket_width").toString());
            if (!bins) return owner->presentExplored(whole);  // no ticket yet
            owner->sources_.atlas(start, end, bins, [owner, whole](QJsonObject explored, QString scoped) {
                if (!owner) return;
                const bool usable = scoped.isEmpty() && explored.value("schema") == "PGN_TICKET_ATLAS_V1";
                owner->presentExplored(usable ? explored : whole);
            });
        });
    }
    void presentExplored(const QJsonObject& view) {
        busy_ = false;
        presentReading("registry", false);
        explored_ = shown_ = view;
        presentAtlas(false);
    }
    void presentAtlas(bool focused) {
        // The WebView needs aggregate occupancy only. CoreRuntime validated
        // the exact decimal bounds and anchor before delivering this view.
        shown_.remove("details");
        present({{"status", "ready"}, {"focused", focused}, {"atlas", shown_}});
    }
    // One bin per ticket when they fit, 512 bins otherwise; 0 when the range is not usable.
    static int atlasBins(const QString& start, const QString& end, const QString& width) {
        static const QRegularExpression decimal(QStringLiteral("\\A(?:0|[1-9][0-9]{0,159})\\z"));
        for (const auto& text : {start, end, width})
            if (!decimal.match(text).hasMatch()) return 0;
        using boost::multiprecision::cpp_int;
        const cpp_int a(start.toStdString()), b(end.toStdString()), w(width.toStdString());
        if (a >= b || w == 0) return 0;
        const cpp_int tickets = (b - a + w - 1) / w;
        return tickets > 512 ? 512 : tickets.convert_to<int>();
    }
    // bin: 1-based bin of the registry on screen; 0 goes back to the explored range.
    void focusAtlas(int bin) {
        if (!ready_ || busy_ || explored_.isEmpty()) return;
        if (bin <= 0) {
            shown_ = explored_;
            presentAtlas(false);
            return;
        }
        const auto chosen = shown_.value("bins").toArray().at(bin - 1).toObject();
        const auto start = chosen.value("start").toString(), end = chosen.value("end").toString();
        const int bins = atlasBins(start, end, shown_.value("ticket_width").toString());
        if (!bins) return;
        busy_ = true;
        const QPointer<LensHost> owner(this);
        sources_.atlas(start, end, bins, [owner](QJsonObject view, QString error) {
            if (!owner) return;
            owner->busy_ = false;
            const bool usable = error.isEmpty() && view.value("schema") == "PGN_TICKET_ATLAS_V1";
            owner->shown_ = usable ? view : owner->explored_;
            owner->presentAtlas(usable);
        });
    }

    // Revealed reports of the current chain, sent in bounded pages.
    void refreshDisclosures() {
        if (!ready_ || readingDisclosures_ || (disclosed_.isValid() && !disclosed_.hasExpired(5000))) return;
        disclosed_.start();
        if (!sources_.disclosures) {
            present({{"channel", "disclosures"}, {"status", "unavailable"},
                     {"error", "Revealed reports need a full node or the network gateway."}});
            return;
        }
        readingDisclosures_ = true;
        presentReading("reports", true);
        if (!std::exchange(disclosuresAgain_, false)) present({{"channel", "disclosures"}, {"status", "loading"}});
        const QPointer<LensHost> owner(this);
        sources_.disclosures([owner](QJsonObject snapshot, QString error) {
            if (!owner) return;
            owner->readingDisclosures_ = false;
            owner->presentReading("reports", false);
            if (!error.isEmpty() || snapshot.value("schema") != "PGN_NUMBER_LENS_DISCLOSURES_V1") {
                if (error.isEmpty()) error = QStringLiteral("The revealed reports could not be verified");
                owner->present({{"channel", "disclosures"}, {"status", "unavailable"}, {"error", NodePresence::plain(error).left(300)}});
                if (owner->chainWaiting_)  // still waiting: the gaps are read as soon as the grid is
                    owner->presentExtremes("chain", "unavailable", QStringLiteral("The ticket grid is unknown: ") + NodePresence::plain(error));
                if (!owner->counts_)
                    owner->countsUnavailable(NodePresence::plain(error));
                owner->disclosed_.invalidate();
                owner->releaseExports("disclosures-", NodePresence::plain(error));
                if (owner->chainWaiting_) owner->releaseExports("published-", NodePresence::plain(error));
                owner->askAgain(owner->disclosuresAgain_, owner->disclosuresTimer_, &LensHost::refreshDisclosures);
                return;
            }
            owner->snapshot_ = snapshot;
            owner->presentReports();
            owner->releaseExports("disclosures-", {});
            owner->countGaps();
            if (std::exchange(owner->chainWaiting_, false)) owner->readChainExtremes();
        }, [owner](int read, int total) { if (owner) owner->presentReading("reports", true, read, total); });
    }

    // How many gaps were found for each size, in every audited range whose complete list is on this computer. The lists are
    // read on a worker thread, one reading at a time; reports read meanwhile are counted by the next one. The figures on
    // screen stay until then.
    using GapCounts = std::shared_ptr<const science::gap_counts::Result>;
    void countGaps() {
        if (counting_) {
            countAgain_ = true;
            return;
        }
        counting_ = true;
        science::gap_counts::Places places{sources_.genesis, sources_.extraCorpusFile ? sources_.extraCorpusFile() : QString(),
                                           sources_.minerRoots, sources_.countsFile, sources_.listsFile};
        listsSeen_ = listsStamp();
        if (!counts_ && ticketsWanted_) present({{"channel", "gap-tickets"}, {"status", "reading"}});
        auto* watcher = new QFutureWatcher<GapCounts>(this);
        auto why = std::make_shared<QString>();
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, why] {
            watcher->deleteLater();
            counting_ = false;
            if (*countsStop_) return;
            if (watcher->future().resultCount()) counts_ = watcher->result();
            else if (!counts_) countsUnavailable(*why);
            sendTickets();
            if (std::exchange(countAgain_, false)) countGaps();
        });
        watcher->setFuture(QtConcurrent::run([places, why, snapshot = snapshot_, stop = countsStop_](QPromise<GapCounts>& promise) {
            try {
                promise.addResult(std::make_shared<const science::gap_counts::Result>(science::gap_counts::count(places, snapshot, stop.get())));
            } catch (const std::exception& error) {
                *why = QString::fromUtf8(error.what());
            }
        }));
    }
    void countsUnavailable(const QString& why) {
        if (ticketsWanted_) present({{"channel", "gap-tickets"}, {"status", "unavailable"}, {"error", why.left(300)}});
    }
    // The counts of each ticket: the page adds up its views itself. Sent once it asks, then only what is new: a page
    // that asks again holds nothing any more. A sending cut short by a newer one is not counted as held.
    // The complete lists of the tickets on screen: the corpus service fetches those that are not here (horizon_corpus.h).
    void wantLists(const QJsonArray& tickets) {
        QVariantList wanted;
        for (const auto& ticket : tickets)
            if (const auto number = ticket.toInteger(); number > 0 && wanted.size() < 1000) wanted.append(number);
        setProperty("pgn_wanted_lists", wanted);
    }
    // Lists arrive while the page is open: they are counted as they come.
    QList<QDateTime> listsStamp() const {
        QList<QDateTime> stamp;
        for (const auto& file : {sources_.extraCorpusFile ? sources_.extraCorpusFile() : QString(), sources_.listsFile})
            for (const auto* end : {"", "-wal"}) stamp.append(file.isEmpty() ? QDateTime() : QFileInfo(file + end).lastModified());
        return stamp;
    }
    void watchLists() {
        if (listsClock_) return;
        listsClock_ = new QTimer(this);
        connect(listsClock_, &QTimer::timeout, this, [this] { if (isVisible() && !counting_ && listsStamp() != listsSeen_) countGaps(); });
        listsClock_->start(4000);
    }
    void askTickets() {
        watchLists();
        ticketsWanted_ = true;
        ticketsHeld_.reset();
        if (!counts_) return present({{"channel", "gap-tickets"}, {"status", counting_ || readingDisclosures_ ? "reading" : "unavailable"}});
        sendTickets();
    }
    void sendTickets() {
        if (!ticketsWanted_ || !counts_) return;
        const QPointer<LensHost> owner(this);
        presentRows(QStringLiteral("gap-tickets"), [now = counts_, held = ticketsHeld_, generation = ++ticketsGeneration_] {
            return science::gap_counts::ticketPackets(*now, held.get(), generation);
        }, [owner, now = counts_] { if (owner) owner->ticketsHeld_ = now; });
        sendOwnTickets();
    }
    // The pairs of gaps out of the norm, read again in the complete lists for each length, source and quint asked. One reading
    // at a time, on a worker thread; of the questions that come meanwhile only the last one is answered.
    void askCloseGaps(const QJsonObject& message) {
        closeWanted_ = message;
        if (std::exchange(closeBusy_, true)) return;
        readCloseGaps();
    }
    void readCloseGaps() {
        const auto asked = std::exchange(closeWanted_, {});
        const bool own = asked.value("source").toString() == QLatin1String("own");
        const auto least = quint64(std::clamp<qint64>(asked.value("least").toInteger(1000), 1000, 4000));
        std::optional<QSet<qint64>> only;
        if (own) {
            only.emplace();
            if (tickets_) for (const auto& number : *tickets_) only->insert(number.toLongLong());
        }
        const science::gap_counts::Places places{sources_.genesis, sources_.extraCorpusFile ? sources_.extraCorpusFile() : QString(),
                                                 sources_.minerRoots, {}, sources_.listsFile};
        auto* watcher = new QFutureWatcher<QJsonObject>(this);
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
            watcher->deleteLater();
            if (*countsStop_) return;
            present(watcher->result());
            if (closeWanted_.isEmpty()) closeBusy_ = false;
            else readCloseGaps();
        });
        watcher->setFuture(QtConcurrent::run([places, least, only, own, key = asked.value("key"), snapshot = snapshot_, quint = quint_, stop = countsStop_] {
            QJsonObject packet;
            try {
                const auto shown = science::quints::only(snapshot, science::quints::partOf(quint));
                packet = science::close_gaps::packet(science::close_gaps::read(places, shown, least, only ? &*only : nullptr, stop.get()), least);
            } catch (const std::exception& error) {
                packet = {{"channel", "close-gaps"}, {"status", "unavailable"}, {"least", qint64(least)}, {"error", QString::fromUtf8(error.what()).left(300)}};
            }
            packet.insert("source", own ? "own" : "chain");
            packet.insert("key", key);
            return packet;
        }));
    }
    void sendOwnTickets() {
        if (!ticketsWanted_ || !counts_) return;
        presentRows(QStringLiteral("gap-tickets-own"), [now = counts_, tickets = tickets_, fetch = sources_.fullNode] {
            std::optional<QSet<qint64>> mine;
            if (tickets) {
                mine.emplace();
                for (const auto& number : *tickets) mine->insert(number.toLongLong());
            }
            auto packet = science::gap_counts::ownPacket(*now, mine);
            packet.insert("fetch", fetch);
            return QList<QJsonObject>{packet};
        });
    }

    // The optional corpus is built by a full node from its own chain only.
    bool corpusAvailable() const { return sources_.fullNode && !sources_.corpusFolder.isEmpty() && sources_.ownPage; }

    void presentCorpus() {
        if (!corpusAvailable()) {
            present({{"channel", "corpus"}, {"status", "unsupported"}});
            return;
        }
        if (corpus_ && corpus_->running()) return;
        auto manifest = wallet::readRevealedCorpus(sources_.corpusFolder, sources_.genesis);
        if (manifest.isEmpty()) present({{"channel", "corpus"}, {"status", "absent"}});
        else present({{"channel", "corpus"}, {"status", "ready"}, {"manifest", manifest}});
    }

    void buildCorpus() {
        if (!corpusAvailable()) { presentCorpus(); return; }
        if (corpus_ && corpus_->running()) return;
        present({{"channel", "corpus"}, {"status", "building"}, {"read", 0}, {"total", 0}});
        const QPointer<LensHost> owner(this);
        auto read = sources_.ownPage;
        corpus_ = wallet::RevealedCorpusBuild::start(sources_.corpusFolder, sources_.genesis,
            [read](int offset, wallet::DisclosedPageReply reply) { read(offset, std::move(reply)); },
            [owner](qint64 done, qint64 total) {
                if (owner) owner->present({{"channel", "corpus"}, {"status", "building"}, {"read", done}, {"total", total}});
            },
            [owner](QJsonObject, QString error) {
                if (!owner) return;
                if (!error.isEmpty() && error != "cancelled")
                    owner->present({{"channel", "corpus"}, {"status", "failed"}, {"error", error.left(300)}});
                else owner->presentCorpus();
            });
    }

    void deleteCorpus() {
        if (!corpusAvailable() || (corpus_ && corpus_->running())) return;
        if (!wallet::removeRevealedCorpus(sources_.corpusFolder))
            present({{"channel", "corpus"}, {"status", "failed"}, {"error", "The corpus files could not be removed"}});
        else presentCorpus();
    }

private:
    const QJsonObject& data() {
        if (data_.isEmpty()) data_ = number_lens::pageData(pageBytes());
        return data_;
    }

    // A file the page asks for: which one, and the number of the request. Every answer carries both, so that the page never
    // takes a file still being written for the one asked after it.
    struct ExportAsk {
        QString key;
        qint64 op = 0;
    };
    static ExportAsk askOf(const QJsonObject& message) {
        return {message.value("event") == "export-findings" ? QStringLiteral("findings") : message.value("key").toString(), message.value("op").toInteger()};
    }
    static QJsonObject about(const ExportAsk& ask, const QString& status, QJsonObject packet = {}) {
        packet.insert("channel", "export");
        packet.insert("key", ask.key);
        packet.insert("op", ask.op);
        packet.insert("status", status);
        return packet;
    }
    // The same file asked twice (a double click) is one file: the later request speaks for both.
    void join(ExportAsk& waiting, const ExportAsk& later) {
        if (waiting.op != later.op) present(about(waiting, "joined"));
        waiting = later;
    }

    // A file of the chain always holds its newest block: the blocks found since the last read are read first (Alex,
    // 23 Dec 2026). When they cannot be read, nothing is saved by itself: one file without them would pass for the whole
    // chain. The page then offers what Horizon already holds, by its last block (held).
    void saveExport(const ExportAsk& ask, bool held) {
        const bool reports = ask.key.startsWith("disclosures-"), gaps = ask.key.startsWith("published-");
        if (!held && ((reports && sources_.disclosures) || (gaps && sources_.fullNode && sources_.blocks.tip))) {
            present(about(ask, "reading"));
            for (auto& waiting : exportsWaiting_)
                if (waiting.key == ask.key) return join(waiting, ask);
            exportsWaiting_.append(ask);
            if (gaps) readChainExtremes();
            else {
                disclosed_.invalidate();
                refreshDisclosures();
            }
            return;
        }
        writeExport(ask, held);
    }

    void releaseExports(const QString& family, const QString& error) {
        const QPointer<LensHost> owner(this);
        for (const auto& ask : std::exchange(exportsWaiting_, {})) {
            if (!ask.key.startsWith(family)) {
                exportsWaiting_.append(ask);
                continue;
            }
            if (!error.isEmpty()) {
                const auto gaps = gapIndex_ ? gapIndex_->snapshot() : science::PublishedGapSnapshot{};
                const qint64 height = family == "published-" ? gaps.gaps.isEmpty() ? 0 : gaps.height : snapshot_.value("height").toInteger();
                present(about(ask, "failed", {{"held", height}, {"error", QStringLiteral("the newest blocks could not be read (%1)").arg(NodePresence::plain(error).left(200))}}));
                continue;
            }
            // Out of the reader's own answer: choosing the file waits for the user.
            QTimer::singleShot(0, this, [owner, ask] { if (owner) owner->writeExport(ask); });
        }
    }

    // One file to write: its name, what the user is told before choosing where it goes, and its writer.
    struct ExportPlan {
        ExportAsk ask;
        QString fileName, what, note;
        number_lens::ExportWrite write;
        QByteArray holds;  // what tells two lists of the same key apart
    };
    static QString grouped(qint64 number) { return QLocale(QLocale::English, QLocale::UnitedStates).toString(number); }
    static QString counted(qint64 count, const QString& thing) { return grouped(count) + ' ' + thing + (count == 1 ? "" : "s"); }
    void refuse(const ExportAsk& ask, const QString& error) { present(about(ask, "failed", {{"error", error}})); }

    // listed: the gaps of a list of the page, when only they are asked for.
    void writeExport(const ExportAsk& ask, bool held = false, const science::PublishedGapSnapshot* listed = nullptr, const QByteArray& holds = {}) {
        const auto& key = ask.key;
        const auto kind = key.endsWith("-json") ? QStringLiteral("json") : QStringLiteral("csv");
        const bool csv = kind == "csv";
        const auto newer = [held](qint64 height) {
            return held ? QStringLiteral("Blocks after %1 could not be read and are not in the file. ").arg(height) : QString();
        };
        if (key == "disclosures-csv" || key == "disclosures-json") {
            if (snapshot_.isEmpty()) return refuse(ask, "no revealed reports are loaded yet");
            const auto shown = shownReports();  // the file holds what the page shows
            const auto height = shown.value("height").toInteger();
            const auto count = shown.value("rows").toArray().size();
            writeFile({ask, QStringLiteral("pgn-revealed-reports-h%1%2.%3").arg(height).arg(science::quints::fileMark(quint_), kind),
                       QStringLiteral("%1, up to block %2").arg(counted(count, "report")).arg(height), newer(height),
                       [csv, snapshot = shown](QIODevice& out, number_lens::ExportRun& run) {
                           const auto rows = snapshot.value("rows").toArray();
                           if (csv) wallet::writeDisclosuresCsv(snapshot, out, run.step());
                           else number_lens::writeJsonRows(out, snapshot, QStringLiteral("rows"), rows.size(),
                                                           [&rows](qsizetype i) { return rows.at(i).toObject(); }, run.step());
                           return QString();
                       }});
            return;
        }
        const auto origin = snapshot_.value("range_origin").toString(), width = snapshot_.value("ticket_width").toString();
        if (key == "own-gaps-csv") {
            if (ownScan_.reports.isEmpty()) return refuse(ask, "no gap is loaded yet");
            if (listed) {
                writeFile({ask, QStringLiteral("pgn-your-gaps-%1-listed.csv").arg(listed->gaps.size()), counted(listed->gaps.size(), "listed gap"), {},
                           [gaps = listed->gaps, origin, width](QIODevice& out, number_lens::ExportRun& run) {
                               science::writeListedOwnGapsCsv(gaps, origin, width, out, run.step());
                               return QString();
                           }, holds});
                return;
            }
            writeFile({ask, QStringLiteral("pgn-your-gaps.csv"), QStringLiteral("every gap of your reports"), {},
                       [state = sources_.minerState, genesis = sources_.genesis, origin, width](QIODevice& out, number_lens::ExportRun& run) {
                           qsizetype skipped = 0;
                           const auto why = science::writeOwnGapsCsv(state, genesis, origin, width, out, &run.stop, &skipped, run.step());
                           if (skipped) run.note = QStringLiteral("Damaged reports on this computer, not in the file: %1. ").arg(skipped);
                           return why;
                       }});
            return;
        }
        if (key == "published-csv" || key == "published-json") {
            const auto gaps = listed ? *listed
                                     : science::quints::only(gapIndex_ ? gapIndex_->snapshot() : science::PublishedGapSnapshot{}, science::quints::partOf(quint_));
            if (gaps.gaps.isEmpty()) return refuse(ask, "no gap is loaded yet");
            // Blocks nobody can read: the name of the file says it too, for whoever receives it.
            const auto lost = gaps.unreadableHeights.size();
            const auto part = science::quints::fileMark(quint_) + (listed ? QStringLiteral("-%1-listed").arg(gaps.gaps.size()) : lost ? QStringLiteral("-incomplete") : QString());
            const auto what = counted(gaps.gaps.size(), listed ? "listed gap" : "gap");
            writeFile({ask, QStringLiteral("pgn-published-gaps-h%1%2.%3").arg(gaps.height).arg(part, kind),
                       QStringLiteral("%1, up to block %2").arg(what).arg(gaps.height) +
                           (lost ? QStringLiteral(", %1 missing").arg(counted(lost, "unreadable block")) : QString()),
                       newer(gaps.height) + (lost ? QStringLiteral("Blocks whose gaps could not be read, not in the file: %1. ").arg(lost) : QString()),
                       [csv, gaps, chosen = listed != nullptr, origin, width](QIODevice& out, number_lens::ExportRun& run) {
                           auto head = science::publishedGapsHead(gaps);
                           if (chosen) head.insert("listed", gaps.gaps.size());
                           if (csv) science::writePublishedGapsCsv(gaps, origin, width, out, run.step());
                           else number_lens::writeJsonRows(out, head, QStringLiteral("gaps"), gaps.gaps.size(),
                                                           [&](qsizetype i) { return science::publishedGapJson(gaps.gaps.at(i), origin, width); }, run.step());
                           return QString();
                       }, holds});
            return;
        }
        const auto file = number_lens::pageExport(data(), key);
        if (!file) return refuse(ask, "this export is not available");
        writeBytes(ask, file->fileName, QStringLiteral("the exact sieve"), file->bytes);
    }

    // A list of the page, exactly as it is shown: the Workbench selection, or a filtered table. The page says which gaps, in
    // which order; everything written about them is what Horizon sent to the screen. Checked before a file is named.
    void writeList(const number_lens::PageList& list) {
        const auto ask = askOf(list.head);
        const auto key = ask.key;
        if (list.rows.isEmpty()) return refuse(ask, "the list is empty");
        const bool workbench = key == "workbench-csv" || key == "workbench-json";
        const bool own = workbench ? list.head.value("source") == "own" : key == "own-gaps-csv";
        const auto sent = own ? science::ownGapSnapshot(ownScan_) : shownGaps_;
        if (const int seen = list.head.value("height").toInt(); !own && seen != sent.height)
            return refuse(ask, QStringLiteral("the list on screen stops at block %1 and Horizon has read block %2. Press Refresh, then export again")
                                   .arg(grouped(seen), grouped(sent.height)));
        struct Listed {
            std::optional<science::PublishedGapSnapshot> gaps;
            QByteArray holds;
        };
        auto* watcher = new QFutureWatcher<Listed>(this);
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, ask, workbench, head = list.head] {
            const auto listed = watcher->result();
            watcher->deleteLater();
            if (!listed.gaps) refuse(ask, "the list on screen is not the one Horizon holds. Press Refresh, then export again");
            else if (workbench) writeSelection(ask, head, *listed.gaps, listed.holds + head.value("view").toString().toUtf8());
            else writeExport(ask, false, &*listed.gaps, listed.holds);
        });
        watcher->setFuture(QtConcurrent::run([sent, rows = list.rows]() -> Listed {
            auto listed = sent;
            if (!science::keepListedGaps(listed, rows)) return {};
            return {std::move(listed), QCryptographicHash::hash(QJsonDocument(rows).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256)};
        }));
    }

    void writeSelection(const ExportAsk& ask, const QJsonObject& head, const science::PublishedGapSnapshot& listed, const QByteArray& holds) {
        const auto key = head.value("key").toString();
        const bool csv = key.endsWith("-csv"), own = head.value("source") == "own", placed = listed.height >= 0;
        const auto count = listed.gaps.size();
        const QJsonObject about{{"schema", "PGN_NUMBER_LENS_SELECTION_V1"}, {"genesis", sources_.genesis}, {"source", own ? "own" : "chain"},
                                {"height", placed ? QJsonValue(listed.height) : QJsonValue()}, {"view", head.value("view").toString().left(400)}};
        writeFile({ask, QStringLiteral("pgn-workbench-%1%2-%3-gaps.%4").arg(own ? "your-reports" : "chain", placed ? QStringLiteral("-h%1").arg(listed.height) : QString()).arg(count).arg(csv ? "csv" : "json"),
                   counted(count, "selected gap") + (placed ? QStringLiteral(", up to block %1").arg(listed.height) : QString()), {},
                   [csv, gaps = listed.gaps, about](QIODevice& out, number_lens::ExportRun& run) {
                       if (csv) science::writeSelectionCsv(gaps, out, run.step());
                       else number_lens::writeJsonRows(out, about, QStringLiteral("gaps"), gaps.size(),
                                                       [&gaps](qsizetype i) { return science::selectedGapJson(gaps.at(i)); }, run.step());
                       return QString();
                   }, holds});
    }

    // Findings notebook: the page's pinned findings, checked and cleaned before anything is written.
    void saveFindings(const ExportAsk& ask, const QJsonArray& findings) {
        QString error;
        const auto bytes = science::confidence::findingsFile(findings, &error);
        if (!bytes) return refuse(ask, error);
        writeBytes(ask, QStringLiteral("pgn-number-lens-findings.json"), counted(findings.size(), "finding"), *bytes, findings.size());
    }

    // count: what the saved line counts, 0 for nothing.
    void writeBytes(const ExportAsk& ask, const QString& fileName, const QString& what, const QByteArray& bytes, qsizetype count = 0) {
        writeFile({ask, fileName, what, {}, [bytes, count](QIODevice& out, number_lens::ExportRun& run) { out.write(bytes); run.done = count; return QString(); }, bytes});
    }

    void cancelExport(qint64 op) {
        exportsWaiting_.removeIf([&](const ExportAsk& ask) {
            if (ask.op != op) return false;
            present(about(ask, "cancelled"));
            return true;
        });
        for (const auto& run : std::as_const(exportRuns_)) if (run->op == op) run->stop = true;
    }

    // The user names the file, then a worker thread writes it: the window never waits for the rows. One file is named at
    // a time: the same one asked twice (a double click) is asked once, another one waits its turn.
    void writeFile(const ExportPlan& plan) {
        present(about(plan.ask, "naming"));
        for (auto& other : exportPlans_)
            if (other.ask.key == plan.ask.key && other.fileName == plan.fileName && other.holds == plan.holds) return join(other.ask, plan.ask);
        exportPlans_.append(plan);
        // Out of the message of the page: the second click of a double click is then heard while the first is answered.
        if (exportPlans_.size() == 1) QTimer::singleShot(0, this, [this] { nameFiles(); });
    }
    // Offered in the folder of the last file, or in Documents when it is gone or out of reach.
    void nameFiles() {
        const auto documents = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
        const auto last = QSettings().value(ExportFolder).toString();
        if (last.isEmpty()) return nameFile(documents);
        number_lens::askPlace(this, [last] { return QDir(last).exists(); },
                              [this, last, documents](number_lens::Place place) { nameFile(place == number_lens::Place::There ? last : documents); });
    }
    void nameFile(const QString& folder) {
        const QPointer<LensHost> owner(this);
        const auto path = chooseFile(ExportPlan(exportPlans_.first()), folder);
        if (!owner) return;
        const auto next = exportPlans_.takeFirst();  // asked again meanwhile, it answers the later request
        if (path.isEmpty()) present(about(next.ask, "cancelled"));
        else runExport(next, path);
        if (!exportPlans_.isEmpty()) nameFiles();
    }
    QString chooseFile(const ExportPlan& plan, const QDir& folder) {
        const bool csv = plan.fileName.endsWith(".csv");
        const auto excel = QStringLiteral("Excel workbook (*.xlsx)");
        QString path = folder.filePath(plan.fileName), kind;
        for (bool again = true; again;) {
            path = QFileDialog::getSaveFileName(window(), QStringLiteral("Save %1 (%2)").arg(plan.what, csv ? "CSV" : "JSON"), path,
                                                csv ? QStringLiteral("CSV (*.csv);;") + excel : QStringLiteral("JSON (*.json)"), &kind);
            // Excel chosen under a name that says otherwise: the name follows, and is asked again when it is taken.
            again = false;
            if (path.isEmpty() || kind != excel || workbook(path)) continue;
            if (path.endsWith(".csv", Qt::CaseInsensitive)) path.chop(4);
            path += ".xlsx";
            again = QFileInfo::exists(path);
        }
        if (!path.isEmpty()) QSettings().setValue(ExportFolder, QFileInfo(path).absolutePath());
        return path;
    }

    static bool workbook(const QString& path) { return path.endsWith(".xlsx", Qt::CaseInsensitive); }
    // The rows of the CSV, in a workbook where Excel does not round the primes.
    static number_lens::ExportWrite asWorkbook(const ExportPlan& plan) {
        return [write = plan.write, sheet = QFileInfo(plan.fileName).completeBaseName()](QIODevice& out, number_lens::ExportRun& run) {
            XlsxFile book(out, sheet);
            const auto why = write(book, run);
            if (why.isEmpty() && !run.stop) book.finish();
            return why;
        };
    }

    void runExport(const ExportPlan& plan, const QString& path) {
        const auto run = std::make_shared<number_lens::ExportRun>();
        run->op = plan.ask.op;
        exportRuns_.append(run);
        const auto tell = [this, ask = plan.ask, name = QFileInfo(path).fileName(), run] {
            present(about(ask, "writing", {{"file", name}, {"done", qint64(run->done)}, {"total", qint64(run->total)}}));
        };
        tell();
        auto* watcher = new QFutureWatcher<QString>(this);
        auto* progress = new QTimer(watcher);
        connect(progress, &QTimer::timeout, this, tell);
        progress->start(500);
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, progress, ask = plan.ask, note = plan.note, path, run] {
            const auto error = watcher->result();
            progress->stop();
            watcher->deleteLater();
            exportRuns_.removeAll(run);
            const QFileInfo file(path);
            auto reply = about(ask, error.isEmpty() ? "saved" : run->stop ? "cancelled" : "failed", {{"file", file.fileName()}});
            if (error.isEmpty()) {
                reply.insert("saved", exportPaths_.size());
                exportPaths_.append(file.absoluteFilePath());
                reply.insert("rows", qint64(run->total ? run->total : run->done));
                reply.insert("folder", QDir::toNativeSeparators(file.absolutePath()));
                reply.insert("size", QLocale(QLocale::English, QLocale::UnitedStates).formattedDataSize(run->size, 1, QLocale::DataSizeTraditionalFormat));
                reply.insert("note", (note + run->note).trimmed());
            } else reply.insert("error", error.left(300));
            present(reply);
        });
        watcher->setFuture(QtConcurrent::run([path, write = plan.fileName.endsWith(".csv") && workbook(path) ? asWorkbook(plan) : plan.write, run] {
            const auto error = number_lens::saveWhole(path, write, *run);
            if (error.isEmpty()) run->size = QFileInfo(path).size();
            return error;
        }));
    }

    // A file saved since Horizon started, by the number its line carries: opened by the program of its kind, or shown in
    // its folder.
    void openExport(qint64 op, int saved, bool folder) {
        const auto path = exportPaths_.value(saved);
        if (path.isEmpty()) return;
        number_lens::askPlace(this, [path] { return QFileInfo::exists(path); }, [this, path, op, saved, folder](number_lens::Place place) { openPlace(path, op, saved, folder, place); });
    }
    void openPlace(const QString& path, qint64 op, int saved, bool folder, number_lens::Place place) {
        const QFileInfo file(path);
        const auto lost = [this, &file, op, saved](const QString& error) {
            present({{"channel", "export"}, {"op", op}, {"status", "lost"}, {"saved", saved}, {"error", error}, {"folder", QDir::toNativeSeparators(file.absolutePath())}});
        };
        if (place == number_lens::Place::Silent) return lost(QStringLiteral("The drive of %1 does not answer: connect it, then try again").arg(file.fileName()));
        if (place == number_lens::Place::Gone) return lost(QStringLiteral("The file %1 is no longer there").arg(file.fileName()));
        if (!folder) {
            if (!QDesktopServices::openUrl(QUrl::fromLocalFile(path))) lost(QStringLiteral("No program of this computer opens %1").arg(file.fileName()));
            return;
        }
#ifdef Q_OS_WIN
        QProcess explorer;
        explorer.setProgram(QStringLiteral("explorer.exe"));
        explorer.setNativeArguments(number_lens::explorerSelect(QDir::toNativeSeparators(path)));
        if (explorer.startDetached()) return;
#endif
        QDesktopServices::openUrl(QUrl::fromLocalFile(file.absolutePath()));
    }

    void openLink(const QString& text) {
        if (const auto url = number_lens::pageLink(pageBytes(), text)) QDesktopServices::openUrl(*url);
    }

    static constexpr auto ExportFolder = "numberLens/exportFolder";
    QPointer<QWidget> corpusPage_;
    QString corpusState_;
    std::vector<LinkedCorpus> linkedCorpora_;
    double corpusEdge_{};
    bool corpusAsked_{};  // asked before the page was ready
    NumberLensSources sources_;
    QJsonObject data_, snapshot_;
    QJsonObject explored_, shown_;  // ticket registry: the explored range, and what the page shows of it
    QElapsedTimer attempted_, disclosed_;
    int generation_{};
    std::map<QString, int> rowTurns_;  // reports, gaps: the latest reading sent to the page
    number_lens::PageLists lists_;     // the lists of the page still arriving
    number_lens::HiddenQuestions hidden_;  // what the page asked while its tab was out of sight
    std::map<QString, NullSlot> nullJobs_;
    std::shared_ptr<wallet::RevealedCorpusBuild> corpus_;
    QString chainKey_;                  // the block and the revealed tickets the comparisons below were made for
    QList<QJsonObject> chainPackets_;
    QJsonObject closeWanted_;                  // the last question about close gaps not read yet
    bool closeBusy_ = false;
    std::optional<QSet<QString>> tickets_;  // the ranges of this person on the chain, from every computer; unknown at first
    QSet<int> golds_;                       // and the blocks their Golds made
    bool identityRead_{};
    int identityRevision_{};                // grows with each change of the two sets above
    QString mineKey_;                       // the block and the ranges the packets below were made for
    QList<QJsonObject> minePackets_;
    std::shared_ptr<science::PublishedGapIndex> gapIndex_;  // cached blocks: later reads start at the last one
    std::shared_ptr<science::OwnReportRead> ownRead_;
    std::shared_ptr<science::OwnReportCursor> ownCursor_;
    std::shared_ptr<science::OwnReportRead> declaredRead_;  // Retained-list ceiling
    QString quint_;                            // the part of the chain every chart shows: a quint, a hundred of them, or all of it
    science::PublishedGapSnapshot wholeGaps_;  // the gaps of the whole chain, as last read
    science::PublishedGapSnapshot shownGaps_;  // the gaps of the chain last sent to the screen, for the exports of its lists
    science::OwnReportScan ownScan_;  // the page of reports on screen, for its export
    int gapGeneration_{};
    std::optional<bool> ownAsked_;  // a page of local reports asked meanwhile: true, the next one; false, the first
    int ownJobs_{};
    bool ownPaged_{};
    QElapsedTimer extremesAsked_;
    bool ready_{}, busy_{}, readingDisclosures_{}, chainWaiting_{}, gapsShown_{};
    QList<ExportAsk> exportsWaiting_;  // files asked while their blocks are being read
    QList<ExportPlan> exportPlans_;  // the file being named, and those that wait for it
    QList<std::shared_ptr<number_lens::ExportRun>> exportRuns_;  // files being written
    QStringList exportPaths_;     // the files saved since Horizon started
    bool extremesWanted_ = false, atlasAgain_ = false, disclosuresAgain_ = false, gapsAgain_ = false;  // asked again after no answer
    QTimer atlasTimer_, disclosuresTimer_, gapsTimer_;
    bool counting_{}, countAgain_{};  // the gaps of each size
    QTimer* listsClock_{};
    QList<QDateTime> listsSeen_;  // the lists the last reading found
    GapCounts counts_;
    bool ticketsWanted_{};   // the page adds up the counts of each ticket itself
    GapCounts ticketsHeld_;  // those it holds
    int ticketsGeneration_{};
    const std::shared_ptr<std::atomic_bool> countsStop_ = std::make_shared<std::atomic_bool>(false);
};
}

void setNumberLensCorpus(QWidget* lens, QWidget* page) { static_cast<LensHost*>(lens)->setCorpus(page); }
void setNumberLensCorpusState(QWidget* lens, const QString& state) { static_cast<LensHost*>(lens)->setCorpusState(state); }
void setNumberLensLinkedCorpora(QWidget* lens, const std::vector<LinkedCorpus>& computers) { static_cast<LensHost*>(lens)->setLinkedCorpora(computers); }
void openNumberLensCorpus(QWidget* lens) { static_cast<LensHost*>(lens)->openCorpus(); }
}
#endif

#ifdef Q_OS_WIN
#include "ui/audit3d/audit_native_surface.h"

#include <QCoreApplication>

namespace pgn::ui {
namespace {
class NumberLensView final : public LensHost {
public:
    NumberLensView(NumberLensSources sources, QString assets, QWidget* parent)
        : LensHost(std::move(sources), parent), assets_(std::move(assets)) {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        stage_ = surface_ = new audit3d::Surface(this);
        surface_->onReady = [this] { pageReady(); };
        surface_->onLensRefresh = [this] { refresh(); };
        surface_->onLensEvent = [this](const QJsonObject& message) { receive(message); };
        layout->addWidget(surface_);
        QTimer::singleShot(WarmUpMs, this, [this] { if (!started_) { surface_->setPrewarming(true); begin(); } });
    }

protected:
    void showEvent(QShowEvent* event) override {
        QWidget::showEvent(event);
        surface_->setPrewarming(false);
        shownOnce_ = true;
        if (!started_) begin();
        else shownAgain();
    }
    void begin() {
        started_ = true;
        const auto profile = QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
            .filePath("number-lens-v1");
        const auto program = QDir(QCoreApplication::applicationDirPath());
        surface_->start(assets_, profile, program.filePath("WebView2Loader.dll"), "number-lens.html");
    }
    void present(const QJsonObject& packet) override { surface_->presentNumberLens(packet); }
    QByteArray pageBytes() const override { return surface_->entryBytes(); }

private:
    QString assets_;
    audit3d::Surface* surface_{};
    bool started_{};
};
}

QWidget* createNumberLensViews(NumberLensSources sources, QWidget* parent) {
    const QDir program(QCoreApplication::applicationDirPath());
    const auto assets = program.filePath("assets/number-lens.rcc");
    if (!QFileInfo(assets).isFile() || !sources.atlas) return nullptr;
    return new NumberLensView(std::move(sources), assets, parent);
}
}
#elif defined(PGN_LINUX_NUMBER_LENS)
#include "ui/web/pages.h"

namespace pgn::ui {
namespace {
class LinuxNumberLensView final : public LensHost {
public:
    explicit LinuxNumberLensView(NumberLensSources sources, QWidget* parent) : LensHost(std::move(sources), parent) {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        surface_ = web::createLensSurface(this, {
            [this](const QJsonObject& message) { receive(message); },
            [this] { pageReady(); }
        });
        stage_ = surface_->widget();
        layout->addWidget(stage_);
        QTimer::singleShot(WarmUpMs, this, [this] { begin(); });
    }

protected:
    void showEvent(QShowEvent* event) override {
        QWidget::showEvent(event);
        shownOnce_ = true;
        if (!started_) begin();
        else shownAgain();
    }
    void begin() {
        if (started_) return;
        started_ = true;
        surface_->start();
    }
    void present(const QJsonObject& packet) override {
        for (const auto& call : number_lens::lensCalls(packet)) surface_->runJavaScript(call);
    }
    QByteArray pageBytes() const override { return surface_->pageBytes(); }

private:
    std::unique_ptr<web::LensSurface> surface_;
    bool started_{};
};
}

QWidget* createNumberLensViews(NumberLensSources sources, QWidget* parent) {
    if (!sources.atlas || !web::pagesAvailable()) return nullptr;
    return new LinuxNumberLensView(std::move(sources), parent);
}
}
#else
namespace pgn::ui {
QWidget* createNumberLensViews(NumberLensSources, QWidget*) { return nullptr; }
}
#endif
