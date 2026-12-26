#include "ui/diagnostic_timeline_view.h"
#include "ui/loading_outline.h"
#include "ui/refresh_button.h"
#include "ui/empty_hint.h"
#include "ui/panel_style.h"
#include "ui/screen_motion.h"
#include "ui/wallet_style.h"

#include <QComboBox>
#include <QDateTime>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QSet>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMouseEvent>
#include <QToolTip>
#include <QApplication>
#include <QClipboard>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QTableWidget>
#include <QWheelEvent>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace pgn::ui {
namespace {

using pgn::diagnostics::CheckGroup;
using pgn::diagnostics::TimelineEntry;
using pgn::diagnostics::TimelineTone;

QColor toneColor(int tone)
{
    switch (tone) {
    case 0: return QColor("#69efc5");
    case 1: return QColor("#ffad4a");
    case 2: return QColor("#ff6474");
    default: return QColor("#0a2830");
    }
}

QString lasted(double seconds)
{
    const auto s = qint64(seconds);
    if (seconds > 0 && seconds < 10) return QStringLiteral("%1 s").arg(qRound64(seconds * 10) / 10.);  // "2.7 s"
    if (s < 60) return QStringLiteral("%1 s").arg(s);
    if (s < 3600) return QStringLiteral("%1 min").arg((s + 30) / 60);
    return QStringLiteral("%1 h %2 min").arg(s / 3600).arg(s % 3600 / 60);
}
// Whether the sentence already gives this very number: "2" is not told by "2.4 s", "1259" is told by "1 259".
bool tellsNumber(QString sentence, const QString& number)
{
    static const QRegularExpression thousands(QStringLiteral("(?<=[0-9])[\\x{20}\\x{a0}\\x{202f},](?=[0-9]{3}(?![0-9]))"));
    sentence.remove(thousands);
    return QRegularExpression(QStringLiteral("(?<![0-9.])%1(?![0-9]|[.][0-9])").arg(QRegularExpression::escape(number))).match(sentence).hasMatch();
}
// Whether the sentence already gives this very duration: "2 s" is not told by "12 s", nor "5 min" by "2 h 5 min".
bool tellsTime(const QString& sentence, const QString& time)
{
    return QRegularExpression(QStringLiteral("(?<![0-9.]|h )%1(?![0-9a-z])").arg(QRegularExpression::escape(time))).match(sentence).hasMatch();
}
// The facts recorded with an event, as words: "reason publisher unverified · before that 10 min". The record itself is
// in the tooltip and in what Ctrl+C copies.
QString readableDetail(const QString& detail, const QString& sentence)
{
    const auto document = QJsonDocument::fromJson(detail.toUtf8());
    if (!document.isObject()) return detail;
    QStringList parts;
    const auto facts = document.object();
    for (auto i = facts.begin(); i != facts.end(); ++i) {
        const auto key = i.key();
        if (key == QLatin1String("observed_utc") || key == QLatin1String("utc") || i->isNull()) continue;
        if (key == QLatin1String("previous_lasted_s") && i->isDouble()) {
            parts << QStringLiteral("before that: %1").arg(lasted(i->toDouble()));
            continue;
        }
        // A delay is told in seconds: "retry in: 2.5 s", not "retry in ms: 2500".
        if (key.endsWith(QLatin1String("_ms")) && i->isDouble()) {
            const auto time = QString::number(i->toDouble() / 1000, 'g', 3) + " s";
            if (!tellsTime(sentence, time)) parts << key.chopped(3).replace('_', ' ') + ": " + time;
            continue;
        }
        if (key.endsWith(QLatin1String("_s")) && i->isDouble() && i->toDouble() >= 0) {
            if (const auto time = lasted(i->toDouble()); !tellsTime(sentence, time)) parts << key.chopped(2).replace('_', ' ') + ": " + time;
            continue;
        }
        // A measure carries its unit: "temperature: 63 \u00b0C", not "temperature c: 63".
        static const QList<std::pair<QLatin1String, QString>> units{{QLatin1String("_watts"), QStringLiteral(" W")}, {QLatin1String("_c"), QStringLiteral(" \u00b0C")}, {QLatin1String("_mhz"), QStringLiteral(" MHz")}};
        if (const auto unit = std::find_if(units.begin(), units.end(), [&](const auto& u) { return key.endsWith(u.first); }); unit != units.end() && i->isDouble()) {
            parts << key.chopped(unit->first.size()).replace('_', ' ') + ": " + QString::number(qRound(i->toDouble())) + unit->second;
            continue;
        }
        if (key == QLatin1String("ok")) continue;  // the sentence says whether it worked
        const auto name = QString(key).replace('_', ' ');
        if (i->isBool()) { parts << name + (i->toBool() ? QStringLiteral(": yes") : QStringLiteral(": no")); continue; }
        if (i->isArray()) {
            QStringList items;
            for (const auto& item : i->toArray()) if (const auto word = item.toVariant().toString(); !word.isEmpty()) items << word;
            if (!items.isEmpty() && !sentence.contains(items.join(", "))) parts << name + ": " + items.join(", ");
            continue;
        }
        // A record inside the record, kept as text or as it is: its own facts, in the same words.
        const auto inner = i->isObject() ? i->toObject() : QJsonDocument::fromJson(i->toString().toUtf8()).object();
        if (!inner.isEmpty()) {
            if (const auto words = readableDetail(QString::fromUtf8(QJsonDocument(inner).toJson(QJsonDocument::Compact)), sentence); !words.isEmpty()) parts << name + " (" + words + ")";
            continue;
        }
        QString value = i->isString() ? i->toString() : i->isDouble() ? QString::number(i->toDouble(), 'g', 12) : QString{};
        if (i->isString() && !value.contains(' ')) value.replace('_', ' ');
        // Nothing is said twice: what the sentence already tells is left out.
        if (i->isDouble() ? tellsNumber(sentence, value) || tellsNumber(sentence, QString::number(i->toDouble(), 'f', 1))
                          : QString(sentence).replace(QLatin1Char('_'), QLatin1Char(' ')).contains(value, Qt::CaseInsensitive)) continue;
        if (!value.trimmed().isEmpty()) parts << name + ": " + value;
    }
    return parts.join(QStringLiteral(" \u00b7 "));
}

// The tooltip of a line: its record, one fact a line, never higher or wider than a tooltip should be. What it leaves out is
// counted, with the way to read it.
QString recordTip(const QString& kind, const QString& detail)
{
    constexpr int Lines = 24, Width = 110;
    if (detail.isEmpty()) return kind;
    const auto document = QJsonDocument::fromJson(detail.toUtf8());
    const auto lines = (document.isObject() ? QString::fromUtf8(document.toJson(QJsonDocument::Indented)).trimmed() : detail).split('\n');
    QStringList shown{kind};
    bool wide = false;
    for (int n = 0; n < std::min<qsizetype>(Lines, lines.size()); ++n) {
        wide |= lines[n].size() > Width;
        shown << (lines[n].size() > Width ? lines[n].left(Width - 1) + QString::fromUtf8("\u2026") : lines[n]);
    }
    const auto left = lines.size() - Lines;
    if (left > 0) shown << QString::fromUtf8("\u2026 %1 more line%2").arg(left).arg(left > 1 ? "s" : "");
    if (left > 0 || wide) shown << QStringLiteral("Select this line and press Ctrl+C to read all of it.");
    return shown.join('\n');
}

// One track: a slice per value, -1 empty (Horizon was not observing).
class Track final : public QWidget {
public:
    struct Fact { double at; int tone; };              // an event of this track, 0 to 1 along the two hours
    explicit Track(QWidget* parent) : QWidget(parent), plant_(this)
    {
        setFixedHeight(16);
        setMinimumWidth(240);
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
    }
    std::function<void(int)> onSlice;                  // a click: the events of that moment
    std::function<QString(int)> sliceText;             // what the pointer is on
    int value(int slice) const { return slice >= 0 && slice < values.size() ? values[slice] : -1; }
    void mark(int slice) { if (marked != slice) { marked = slice; update(); } }
    std::function<void(double, int)> onWheel;          // where the pointer is, and which way the wheel turned
    void look(double from, double to) { from_ = from; to_ = to; update(); }
    void tell(const QList<Fact>& list) { facts = list; if (from_ > 0 || to_ < 1) update(); }
    // An event that was not there at the last reading: a mark is planted at its place, then goes out.
    void plant(double at, int tone) { planted_ = {at, tone}; plant_.play(1600, QEasingCurve::Linear); }
    motion::Motion& planting() { return plant_; }
    void set(const QList<int>& slices)
    {
        values = slices;
        setProperty("pgn_timeline_slices", QVariant::fromValue(slices));
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor("#061b22"));
        if (values.isEmpty()) return;
        const double whole = width() / (to_ - from_), w = whole / values.size(), left = -from_ * whole;
        for (int i = 0; i < values.size(); ++i) {
            const QRectF r(left + i * w + 0.5, 1, w - 1, height() - 2);
            if (r.right() < 0 || r.left() > width()) continue;
            if (values[i] < 0) {
                p.setPen(QPen(QColor("#174b56"), 1, Qt::DotLine));
                p.setBrush(Qt::NoBrush);
                p.drawRect(r.adjusted(0, 0, -1, -1));
            } else {
                p.fillRect(r, toneColor(values[i]));
            }
            if (i == marked) {
                p.setPen(QPen(QColor("#e8fffb"), 2));
                p.setBrush(Qt::NoBrush);
                p.drawRect(r.adjusted(1, 0, -1, -1));
            }
        }
        p.setRenderHint(QPainter::Antialiasing);
        // Closer, each event stands at its own second.
        if (from_ > 0 || to_ < 1) for (const auto& f : facts) {
            const double x = left + f.at * whole;
            if (x < -4 || x > width() + 4) continue;
            p.setPen(QPen(QColor("#061b22"), 1));
            p.setBrush(f.tone > 0 ? toneColor(f.tone) : QColor("#e8fffb"));
            p.drawEllipse(QPointF(x, height() / 2.), 4, 4);
        }
        if (plant_.moving()) {
            const double x = left + planted_.at * whole, u = plant_.at() * 1600, up = motion::eased(motion::enter(), u / 350), gone = 1 - motion::part(u, 900, 1600);
            const auto color = motion::faded(planted_.tone > 0 ? QColor("#ffffff") : QColor("#ffad4a"), gone);
            p.setPen(QPen(color, 2));
            p.drawLine(QPointF(x, height()), QPointF(x, height() - (height() - 3) * up));
            p.setPen(Qt::NoPen);
            p.setBrush(color);
            p.drawEllipse(QPointF(x, 3.5), 3.4 * up, 3.4 * up);
            motion::drawGlow(p, QPointF(x, 3.5), 13, color, .8 * up * gone);
        }
    }
    void wheelEvent(QWheelEvent* event) override
    {
        const int turn = event->angleDelta().y();
        if (!turn || !onWheel) return event->ignore();
        onWheel(std::clamp(event->position().x() / std::max(1, width()), 0., 1.), turn);
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        const int slice = sliceAt(event->position().x());
        if (slice >= 0 && sliceText) QToolTip::showText(event->globalPosition().toPoint(), sliceText(slice), this);
    }
    void mousePressEvent(QMouseEvent* event) override
    {
        const int slice = sliceAt(event->position().x());
        if (event->button() == Qt::LeftButton && slice >= 0 && onSlice) onSlice(slice);
    }

private:
    int sliceAt(double x) const { return values.isEmpty() || x < 0 || x >= width() ? -1 : std::min(int(values.size()) - 1, int((from_ + x / width() * (to_ - from_)) * values.size())); }
    QList<int> values;
    QList<Fact> facts;
    double from_{0}, to_{1};
    Fact planted_{};
    motion::Motion plant_;
    int marked = -1;
};

class Timeline final : public QWidget {
public:
    explicit Timeline(QWidget* parent) : QWidget(parent), zoomMove(this)
    {
        setObjectName("pgn-timeline");
        setStyleSheet(dataPanelStyle() + WalletAccountStyle() + "QLineEdit,QComboBox{font:13px 'Segoe UI';min-height:18px;padding:7px 10px;}QComboBox{padding-right:34px;}"
            "QLabel#pgn-timeline-caption{color:#8fb9bd;font-size:11px;font-weight:700;letter-spacing:1px;}");
        auto* box = new QVBoxLayout(this);
        box->setContentsMargins(14, 14, 14, 14);
        box->setSpacing(8);
        caption = new QLabel("LAST TWO HOURS · EMPTY WHERE HORIZON WAS NOT RUNNING");
        caption->setObjectName("pgn-timeline-caption");
        box->addWidget(caption);
        auto* grid = new QGridLayout;
        const char* names[3] = {"core", "mining", "nodes"};
        const char* titles[3] = {"PGN Core", "Mining", "Nodes"};
        for (int k = 0; k < 3; ++k) {
            auto* name = new QLabel(titles[k]);
            tracks[k] = new Track(this);
            tracks[k]->setObjectName(QStringLiteral("pgn-timeline-track-%1").arg(names[k]));
            tracks[k]->onSlice = [this](int slice) { choose(slice == chosenSlice ? -1 : slice); };
            tracks[k]->onWheel = [this](double at, int turn) { zoomAt(at, turn); };
            tracks[k]->sliceText = [this](int slice) { return sliceTimes(slice) + QStringLiteral(" \u00b7 click for what happened then"); };
            grid->addWidget(name, k, 0);
            grid->addWidget(tracks[k], k, 1);
        }
        grid->setColumnStretch(1, 1);
        box->addLayout(grid);
        span = new QLabel;
        span->setObjectName("pgn-timeline-span");
        span->setStyleSheet("color:#7d9aa0;font-size:11px;");
        // Always there, so that the first turn of the wheel moves nothing on the page.
        whole = new QPushButton("Show two hours");
        whole->setObjectName("pgn-timeline-whole");
        whole->setToolTip("Turn the mouse wheel over the tracks to look closer at a moment. This goes back.");
        whole->setEnabled(false);
        auto* under = new QHBoxLayout;
        under->addWidget(span, 1);
        under->addWidget(whole);
        box->addLayout(under);
        zoomMove.onStep = [this] { look(motion::between(lookedFrom, wantedFrom, zoomMove.at()), motion::between(lookedTo, wantedTo, zoomMove.at())); };
        connect(whole, &QPushButton::clicked, this, [this] { goTo(0, 1); });

        auto* bar = new QHBoxLayout;
        filter = new QComboBox;
        filter->setObjectName("pgn-timeline-filter");
        filter->addItem("All events", -1);
        filter->addItem("Problems and points to watch", -2);
        for (const auto group : {CheckGroup::System, CheckGroup::Network, CheckGroup::Chain, CheckGroup::Engine, CheckGroup::Tickets,
                                 CheckGroup::Gpu, CheckGroup::Updater})
            filter->addItem(pgn::diagnostics::checkGroupName(group), int(group));
        refreshButton = new QPushButton("Refresh");
        refreshButton->setObjectName("pgn-timeline-refresh");
        dressRefreshButton(refreshButton);
        search = new QLineEdit;
        search->setObjectName("pgn-timeline-search");
        search->setPlaceholderText("Find an event");
        search->setClearButtonEnabled(true);
        search->setMaximumWidth(280);
        moment = new QPushButton;
        moment->setObjectName("pgn-timeline-moment");
        moment->setToolTip("Show every moment again");
        moment->hide();
        count = new QLabel;
        count->setObjectName("pgn-timeline-count");
        bar->addWidget(filter);
        bar->addWidget(search, 1);
        bar->addWidget(moment);
        bar->addWidget(count, 1);
        bar->addWidget(refreshButton);
        box->addLayout(bar);

        table = new QTableWidget(0, 3);
        table->setObjectName("pgn-timeline-list");
        table->setHorizontalHeaderLabels({"Time", "Group", "What happened"});
        table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        table->verticalHeader()->hide();
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setWordWrap(true);
        table->installEventFilter(this);
        table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
        box->addWidget(table, 1);
        arrival = new screens::RowArrival(table);
        empty = new EmptyHint(table, "Reading the events of this computer\u2026", [this] { return !shown; });

        connect(filter, &QComboBox::currentIndexChanged, this, [this] { apply(); });
        connect(search, &QLineEdit::textChanged, this, [this] { apply(); });
        connect(moment, &QPushButton::clicked, this, [this] { choose(-1); });
        connect(refreshButton, &QPushButton::clicked, this, [this] { if (refresh) refresh(); });
        // Horizon reads the events in another thread, and says here while it does.
        new LoadingOutline(refreshButton, [this] { return property("pgn_reading").toBool() ? QStringLiteral("Reading events\u2026") : QString{}; });
    }

    void present(const QList<TimelineEntry>& list, const pgn::diagnostics::TimelineTracks& t, qint64 nowMs)
    {
        // What happened since the last reading: the entries newer than the newest one known. The first reading is no event.
        const auto known = [](const TimelineEntry& e) { return QStringLiteral("%1|%2|%3").arg(e.atMs).arg(e.kind, e.sentence); };
        // The chosen lines are events, not places in the list: they stay chosen where they go, and leave with their event.
        QSet<QString> chosen;
        for (const auto& index : table->selectionModel()->selectedRows()) if (index.row() < entries.size()) chosen.insert(known(entries[index.row()]));
        qsizetype fresh = 0;
        if (told && !newest.isEmpty()) { while (fresh < list.size() && known(list[fresh]) != newest) ++fresh; if (fresh == list.size()) fresh = 0; }
        newest = list.isEmpty() ? QString() : known(list.first());
        told = true;
        if (fresh) arrival->before();
        entries = list;
        // The moment chosen stays the same moment while the tracks move on; past the two hours it is let go.
        const auto slices = std::max<qsizetype>(1, t.core.size());
        sliceMs = Span / slices;
        if (chosenSlice >= 0) {
            chosenSlice = int((chosenFrom - (nowMs - Span) + sliceMs / 2) / sliceMs);
            if (chosenFrom < nowMs - Span - sliceMs / 2 || chosenSlice < 0) chosenSlice = -1;
        }
        endMs = nowMs;
        for (auto* track : tracks) track->mark(chosenSlice);
        tracks[0]->set(t.core);
        tracks[1]->set(t.mining);
        tracks[2]->set(t.nodes);
        const auto trackOf = [](const TimelineEntry& e) { return e.group == CheckGroup::Chain ? 0 : e.group == CheckGroup::Engine || e.group == CheckGroup::Gpu ? 1 : e.group == CheckGroup::Network ? 2 : -1; };
        QList<Track::Fact> facts[3];
        for (const auto& e : entries) if (const int k = trackOf(e); k >= 0 && e.atMs >= nowMs - Span && e.atMs <= nowMs) facts[k].append({double(e.atMs - (nowMs - Span)) / Span, int(e.tone)});
        for (int k = 0; k < 3; ++k) tracks[k]->tell(facts[k]);
        look(wantedFrom, wantedTo);
        table->setRowCount(int(entries.size()));
        for (int row = 0; row < entries.size(); ++row) {
            const auto& e = entries[row];
            const auto local = QDateTime::fromMSecsSinceEpoch(e.atMs).toLocalTime();
            auto* time = new QTableWidgetItem(local.toString(local.date() == QDate::currentDate() ? "HH:mm:ss" : "dd MMM HH:mm"));
            auto* group = new QTableWidgetItem(pgn::diagnostics::checkGroupName(e.group));
            auto words = readableDetail(e.detail, e.sentence);
            if (words.size() > 300) words = words.left(299) + QString::fromUtf8("\u2026");  // the rest is in the tooltip
            auto* what = new QTableWidgetItem(e.sentence + (words.isEmpty() ? QString{} : "\n" + words));
            what->setToolTip(recordTip(e.kind, e.detail));
            what->setForeground(e.tone == TimelineTone::Normal ? QColor("#e8fffb") : toneColor(int(e.tone)));
            table->setItem(row, 0, time);
            table->setItem(row, 1, group);
            table->setItem(row, 2, what);
        }
        table->clearSelection();
        for (int row = 0; row < entries.size() && !chosen.isEmpty(); ++row)
            if (chosen.contains(known(entries[row]))) table->selectionModel()->select(table->model()->index(row, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows);
        table->resizeRowsToContents();
        apply();
        if (!fresh) return;
        double tall = 0;
        for (int row = 0; row < fresh; ++row) if (!table->isRowHidden(row)) tall += table->rowHeight(row);
        arrival->arrive(QRectF(0, 0, table->viewport()->width(), tall), QColor("#ffad4a"));
        bool planted[3]{};
        for (int row = 0; row < fresh; ++row) if (const int k = trackOf(entries[row]); k >= 0 && !std::exchange(planted[k], true) && entries[row].atMs >= nowMs - Span) tracks[k]->plant(double(entries[row].atMs - (nowMs - Span)) / Span, int(entries[row].tone));
    }

    // ---- Closer: the wheel over a track opens the time around the pointer, one click goes back to the two hours ----
    void look(double from, double to)
    {
        lookFrom = from;
        lookTo = to;
        for (auto* track : tracks) track->look(from, to);
        const auto clock = [&](double at) { return QDateTime::fromMSecsSinceEpoch(endMs - Span + qint64(at * Span)).toLocalTime().toString(to - from < .25 ? "HH:mm:ss" : "HH:mm"); };
        span->setText(QStringLiteral("%1 \u2192 %2 (local time) \u00b7 green fine \u00b7 amber to watch \u00b7 red problem \u00b7 dotted: not observing").arg(clock(from), clock(to)));
        whole->setEnabled(wantedFrom > 0 || wantedTo < 1);
        const int minutes = qRound((to - from) * Span / 60000);
        caption->setText(whole->isEnabled() ? QStringLiteral("A CLOSER LOOK \u00b7 %1 MINUTES OF THE LAST TWO HOURS").arg(minutes) : QStringLiteral("LAST TWO HOURS \u00b7 EMPTY WHERE HORIZON WAS NOT RUNNING"));
    }
    void goTo(double from, double to)
    {
        zoomMove.finish();
        lookedFrom = lookFrom;
        lookedTo = lookTo;
        wantedFrom = from;
        wantedTo = to;
        whole->setEnabled(from > 0 || to < 1);
        zoomMove.play(motion::Move);
    }
    void zoomAt(double at, int turn)
    {
        const double wide = wantedTo - wantedFrom, next = std::clamp(wide * std::pow(.8, turn / 120.), 1. / 24, 1.), held = wantedFrom + at * wide;  // five minutes at the closest
        const double from = std::clamp(held - at * next, 0., 1 - next);
        if (next >= .999) goTo(0, 1); else if (next != wide) goTo(from, from + next);
    }

    void apply()
    {
        const int choice = filter->currentData().toInt();
        const auto words = search->text().trimmed().split(' ', Qt::SkipEmptyParts);
        const auto because = reasons();
        shown = 0;
        for (int row = 0; row < entries.size(); ++row) {
            const auto& e = entries[row];
            bool keep = choice == -1 || (choice == -2 && e.tone != TimelineTone::Normal) || (choice >= 0 && int(e.group) == choice);
            if (keep && chosenSlice >= 0) keep = (e.atMs >= chosenFrom && e.atMs < chosenFrom + sliceMs) || because.contains(row);
            for (const auto& word : words)
                keep = keep && (table->item(row, 2)->text().contains(word, Qt::CaseInsensitive) || table->item(row, 1)->text().contains(word, Qt::CaseInsensitive));
            table->setRowHidden(row, !keep);
            shown += keep;
        }
        const auto all = QStringLiteral("%1 event%2").arg(entries.size()).arg(entries.size() == 1 ? "" : "s");
        count->setText(shown == entries.size() ? all : QStringLiteral("%1 of %2").arg(shown).arg(all));
        setProperty("pgn_timeline_shown", shown);
        moment->setVisible(chosenSlice >= 0);
        if (chosenSlice >= 0) moment->setText(times(chosenFrom) + QString::fromUtf8("  \u2715"));
        empty->setText(entries.isEmpty() ? QStringLiteral("Nothing recorded yet. Events appear here as Horizon observes them.")
                       : chosenSlice >= 0 && words.isEmpty() && choice == -1 ? tracks[0]->value(chosenSlice) < 0 && tracks[1]->value(chosenSlice) < 0 && tracks[2]->value(chosenSlice) < 0
                             ? QStringLiteral("Horizon was not observing at that moment.") : QStringLiteral("Nothing changed at that moment, and nothing was wrong.")
                                                                             : chosenSlice >= 0 ? QStringLiteral("No event matches at that moment. Press the moment above to look at every other one.")
                                                                                                      : QStringLiteral("No event matches. Clear the search or choose All events."));
        empty->refresh();
    }
    // A colour lasts until something changes: a slice without an event of its own still has a reason. For each track that
    // is amber or red there, the last event before it with that colour.
    QSet<int> reasons() const
    {
        QSet<int> rows;
        if (chosenSlice < 0) return rows;
        for (int k = 0; k < 3; ++k) {
            const int tone = tracks[k]->value(chosenSlice);
            if (tone <= 0) continue;
            for (int row = 0; row < entries.size(); ++row) {  // newest first
                const auto& e = entries[row];
                const bool here = k == 0 ? e.group == CheckGroup::Chain : k == 1 ? e.group == CheckGroup::Engine || e.group == CheckGroup::Gpu : e.group == CheckGroup::Network;
                if (here && int(e.tone) == tone && e.atMs < chosenFrom + sliceMs) { rows.insert(row); break; }
            }
        }
        return rows;
    }
    QString sliceTimes(int slice) const
    {
        return times(endMs - Span + slice * sliceMs);
    }
    QString times(qint64 from) const
    {
        const auto clock = [](qint64 ms) { return QDateTime::fromMSecsSinceEpoch(ms).toLocalTime().toString("HH:mm:ss"); };
        return clock(from) + QString::fromUtf8(" \u2192 ") + clock(from + sliceMs);
    }
    void choose(int slice)
    {
        chosenSlice = slice;
        chosenFrom = endMs - Span + slice * sliceMs;
        for (auto* track : tracks) track->mark(slice);
        apply();
    }
    // Ctrl+C gives the time, the group, the sentence and the exact record of the chosen lines: what one pastes to ask for help.
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == table && event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(event)->matches(QKeySequence::Copy)) {
            QStringList lines;
            for (const auto& index : table->selectionModel()->selectedRows()) {
                if (table->isRowHidden(index.row()) || index.row() >= entries.size()) continue;
                const auto& e = entries[index.row()];
                lines << QStringList{table->item(index.row(), 0)->text(), table->item(index.row(), 1)->text(), e.sentence, e.detail}.join('\t').trimmed();
            }
            if (!lines.isEmpty()) QApplication::clipboard()->setText(lines.join('\n'));
            return true;
        }
        return QWidget::eventFilter(watched, event);
    }

    static constexpr qint64 Span = 2 * 3600 * 1000;
    qint64 endMs = 0, sliceMs = Span, chosenFrom = 0;
    int chosenSlice = -1, shown = 0;
    QLineEdit* search{};
    QPushButton* moment{};
    Track* tracks[3]{};
    QLabel *span{}, *count{};
    EmptyHint* empty{};
    QComboBox* filter{};
    QPushButton* refreshButton{};
    QTableWidget* table{};
    QPushButton* whole{};
    QLabel* caption{};
    screens::RowArrival* arrival{};
    motion::Motion zoomMove;
    double lookFrom{0}, lookTo{1}, lookedFrom{0}, lookedTo{1}, wantedFrom{0}, wantedTo{1};
    QString newest;
    bool told{};
    QList<TimelineEntry> entries;
    std::function<void()> refresh;
};

} // namespace

QWidget* createDiagnosticTimelineView(QWidget* parent)
{
    return new Timeline(parent);
}

void presentDiagnosticTimeline(QWidget* view, const QList<TimelineEntry>& entries, const pgn::diagnostics::TimelineTracks& tracks, qint64 nowMs)
{
    if (auto* t = dynamic_cast<Timeline*>(view)) t->present(entries, tracks, nowMs);
}

void setDiagnosticTimelineRefresh(QWidget* view, std::function<void()> refresh)
{
    if (auto* t = dynamic_cast<Timeline*>(view)) t->refresh = std::move(refresh);
}

} // namespace pgn::ui
