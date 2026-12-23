#include "ui/diagnostic_timeline_view.h"
#include "ui/loading_outline.h"
#include "ui/panel_style.h"

#include <QComboBox>
#include <QDateTime>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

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

// One track: a slice per value, -1 empty (Horizon was not observing).
class Track final : public QWidget {
public:
    explicit Track(QWidget* parent) : QWidget(parent) { setFixedHeight(16); setMinimumWidth(240); }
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
        const double w = double(width()) / values.size();
        for (int i = 0; i < values.size(); ++i) {
            const QRectF r(i * w + 0.5, 1, w - 1, height() - 2);
            if (values[i] < 0) {
                p.setPen(QPen(QColor("#174b56"), 1, Qt::DotLine));
                p.setBrush(Qt::NoBrush);
                p.drawRect(r.adjusted(0, 0, -1, -1));
            } else {
                p.fillRect(r, toneColor(values[i]));
            }
        }
    }

private:
    QList<int> values;
};

class Timeline final : public QWidget {
public:
    explicit Timeline(QWidget* parent) : QWidget(parent)
    {
        setObjectName("pgn-timeline");
        setStyleSheet(dataPanelStyle() + "QLabel#pgn-timeline-caption{color:#8fb9bd;font-size:11px;font-weight:700;letter-spacing:1px;}");
        auto* box = new QVBoxLayout(this);
        box->setContentsMargins(14, 14, 14, 14);
        box->setSpacing(8);
        auto* caption = new QLabel("LAST TWO HOURS · EMPTY WHERE HORIZON WAS NOT RUNNING");
        caption->setObjectName("pgn-timeline-caption");
        box->addWidget(caption);
        auto* grid = new QGridLayout;
        const char* names[3] = {"core", "mining", "nodes"};
        const char* titles[3] = {"PGN Core", "Mining", "Nodes"};
        for (int k = 0; k < 3; ++k) {
            auto* name = new QLabel(titles[k]);
            tracks[k] = new Track(this);
            tracks[k]->setObjectName(QStringLiteral("pgn-timeline-track-%1").arg(names[k]));
            grid->addWidget(name, k, 0);
            grid->addWidget(tracks[k], k, 1);
        }
        grid->setColumnStretch(1, 1);
        box->addLayout(grid);
        span = new QLabel;
        span->setObjectName("pgn-timeline-span");
        span->setStyleSheet("color:#7d9aa0;font-size:11px;");
        box->addWidget(span);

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
        count = new QLabel;
        count->setObjectName("pgn-timeline-count");
        bar->addWidget(filter);
        bar->addWidget(refreshButton);
        bar->addWidget(count, 1);
        box->addLayout(bar);

        table = new QTableWidget(0, 3);
        table->setObjectName("pgn-timeline-list");
        table->setHorizontalHeaderLabels({"Time", "Group", "What happened"});
        table->verticalHeader()->hide();
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setWordWrap(true);
        table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
        box->addWidget(table, 1);
        empty = new QLabel("Nothing recorded yet. Events appear here as Horizon observes them.");
        empty->setObjectName("pgn-timeline-empty");
        empty->setStyleSheet("color:#8fb9bd;");
        box->addWidget(empty);

        connect(filter, &QComboBox::currentIndexChanged, this, [this] { apply(); });
        connect(refreshButton, &QPushButton::clicked, this, [this] { if (refresh) refresh(); });
        // Horizon reads the events in another thread, and says here while it does.
        new LoadingOutline(refreshButton, [this] { return property("pgn_reading").toBool() ? QStringLiteral("Reading events\u2026") : QString{}; });
    }

    void present(const QList<TimelineEntry>& list, const pgn::diagnostics::TimelineTracks& t, qint64 nowMs)
    {
        entries = list;
        tracks[0]->set(t.core);
        tracks[1]->set(t.mining);
        tracks[2]->set(t.nodes);
        const auto from = QDateTime::fromMSecsSinceEpoch(nowMs - 2 * 3600 * 1000).toLocalTime().toString("HH:mm");
        span->setText(QStringLiteral("%1 → %2 (local time) · green fine · amber to watch · red problem · dotted: not observing")
                          .arg(from, QDateTime::fromMSecsSinceEpoch(nowMs).toLocalTime().toString("HH:mm")));
        table->setRowCount(int(entries.size()));
        for (int row = 0; row < entries.size(); ++row) {
            const auto& e = entries[row];
            const auto local = QDateTime::fromMSecsSinceEpoch(e.atMs).toLocalTime();
            auto* time = new QTableWidgetItem(local.toString(local.date() == QDate::currentDate() ? "HH:mm:ss" : "dd MMM HH:mm"));
            auto* group = new QTableWidgetItem(pgn::diagnostics::checkGroupName(e.group));
            auto* what = new QTableWidgetItem(e.sentence + (e.detail.isEmpty() ? QString{} : "\n" + e.detail));
            what->setToolTip(e.kind + (e.detail.isEmpty() ? QString{} : "\n" + e.detail));
            what->setForeground(e.tone == TimelineTone::Normal ? QColor("#e8fffb") : toneColor(int(e.tone)));
            table->setItem(row, 0, time);
            table->setItem(row, 1, group);
            table->setItem(row, 2, what);
        }
        table->resizeRowsToContents();
        apply();
    }

    void apply()
    {
        const int choice = filter->currentData().toInt();
        int shown = 0;
        for (int row = 0; row < entries.size(); ++row) {
            const auto& e = entries[row];
            const bool keep = choice == -1 || (choice == -2 && e.tone != TimelineTone::Normal) || (choice >= 0 && int(e.group) == choice);
            table->setRowHidden(row, !keep);
            shown += keep;
        }
        count->setText(QStringLiteral("%1 of %2 event(s)").arg(shown).arg(entries.size()));
        setProperty("pgn_timeline_shown", shown);
        empty->setVisible(entries.isEmpty());
        table->setVisible(!entries.isEmpty());
    }

    Track* tracks[3]{};
    QLabel *span{}, *count{}, *empty{};
    QComboBox* filter{};
    QPushButton* refreshButton{};
    QTableWidget* table{};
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
