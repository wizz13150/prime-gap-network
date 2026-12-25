#include "ui/diagnostic_doctor_view.h"
#include "ui/loading_outline.h"
#include "ui/diagnostic_doctor_model.h"
#include "ui/motion_paint.h"
#include "ui/open_part.h"
#include "ui/panel_style.h"

#include <QDateTime>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace pgn::ui {
namespace {

using pgn::diagnostics::countChecks;

const QList<CheckGroup> groups{CheckGroup::System, CheckGroup::Network, CheckGroup::Chain, CheckGroup::Wallet,
                               CheckGroup::Engine, CheckGroup::Tickets, CheckGroup::Gpu, CheckGroup::Updater};

// Stable object-name keys, whatever the displayed group names become.
QString groupKey(CheckGroup g)
{
    switch (g) {
    case CheckGroup::System: return QStringLiteral("system");
    case CheckGroup::Network: return QStringLiteral("network");
    case CheckGroup::Chain: return QStringLiteral("chain");
    case CheckGroup::Wallet: return QStringLiteral("wallet");
    case CheckGroup::Engine: return QStringLiteral("engine");
    case CheckGroup::Tickets: return QStringLiteral("tickets");
    case CheckGroup::Gpu: return QStringLiteral("gpu");
    case CheckGroup::Updater: return QStringLiteral("updates");
    }
    return {};
}

// The ring of counts: one arc per state, in the order OK, to watch, problem, waiting, not measured.
class Ring final : public QWidget {
public:
    explicit Ring(QWidget* parent) : QWidget(parent), fill_(this) { setFixedSize(96, 96); }
    // The checks run: the last result is dimmed, it is no longer the answer. Nothing turns in the ring.
    void running(bool on) { if (running_ != on) { running_ = on; update(); } }
    // The result just came: the ring fills check by check, what is wrong comes last.
    static constexpr int CheckMs = 45, LastMs = 350, ArcMs = 260;
    int fillMs() const
    {
        const int n = counts.ok + counts.watch + counts.problem + counts.waiting + counts.notMeasured;
        return std::min(n * CheckMs, 1500) + LastMs + ArcMs;
    }
    void fill() { fill_.play(fillMs(), QEasingCurve::Linear); }
    motion::Motion& filling() { return fill_; }
    void set(const pgn::diagnostics::CheckCounts& n, const QString& centre)
    {
        counts = n;
        text = centre;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF box(8, 8, width() - 16, height() - 16);
        const QList<QPair<int, QColor>> parts{{counts.ok, QColor("#69efc5")}, {counts.watch, QColor("#ffad4a")},
                                              {counts.problem, QColor("#ff6474")}, {counts.waiting, QColor("#9fc9d0")},
                                              {counts.notMeasured, QColor("#3c5a60")}};
        int total = 0;
        for (const auto& part : parts) total += part.first;
        p.setPen(QPen(QColor("#174b56"), 9));
        p.drawEllipse(box);
        if (total) {
            int start = 90 * 16, before = 0;
            const int bad = counts.watch + counts.problem;
            const double ms = fill_.at() * fillMs(), pace = double(fillMs() - LastMs - ArcMs) / total;
            p.setOpacity(running_ ? .35 : 1);
            for (int k = 0; k < parts.size(); ++k) {
                const auto& part = parts[k];
                if (!part.first) continue;
                const int span = -int(360.0 * 16 * part.first / total);
                // Its turn: what is fine first, then what is not.
                const bool wrong = k == 1 || k == 2;
                const int turn = wrong ? total - bad + (k == 2 ? counts.watch : 0) : before;
                const double from = turn * pace + (wrong ? LastMs : 0), u = fill_.moving() ? motion::part(ms, from, from + part.first * pace + ArcMs) : 1;
                if (!wrong) before += part.first;
                if (wrong && !running_ && u < 1) { // said above already: its place is shown at once, its light comes last
                    p.setPen(QPen(motion::faded(part.second, .5), 9, Qt::SolidLine, Qt::FlatCap));
                    p.drawArc(box, start, span);
                }
                p.setPen(QPen(part.second, wrong ? 9 + 3 * motion::bump(u, 0, 1) : 9, Qt::SolidLine, Qt::FlatCap));
                // One small arc for each check, as many as were made.
                const double each = 360. * 16 / total, gap = total > 1 ? std::min(3. * 16, each * .3) : 0;
                for (int i = 0; i < part.first; ++i) {
                    const double done = std::clamp(u * part.first - i, 0., 1.);
                    if (done > 0) p.drawArc(box, start - int(i * each + gap / 2), -std::max(1, int((each - gap) * done)));
                }
                if (u > 0 && u < 1) { // the head of the ring while it fills
                    const double head = (start + span * u) / 16. * M_PI / 180;
                    const QPointF spot = QRectF(box).center() + QPointF(std::cos(head) * QRectF(box).width() / 2, -std::sin(head) * QRectF(box).height() / 2);
                    motion::drawGlow(p, spot, 15, part.second, .9);
                    p.setPen(Qt::NoPen);
                    p.setBrush(QColor(242, 255, 251, 220));
                    p.drawEllipse(spot, 2.6, 2.6);
                }
                start += span;
            }
            p.setOpacity(1);
        }
        p.setPen(QColor("#e8fffb"));
        QFont f = font();
        f.setPointSize(13);
        f.setBold(true);
        p.setFont(f);
        p.drawText(rect(), Qt::AlignCenter, text);
    }

private:
    pgn::diagnostics::CheckCounts counts;
    QString text;
    bool running_{};
    motion::Motion fill_;
};

// A card of the strip answers a click and the keyboard like a button.
class StripCard final : public QFrame {
public:
    StripCard()
    {
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::TabFocus);
    }
    std::function<void()> onClick;
    // Every check of the group is fine: a check mark, drawn at its turn when a result just came.
    void setFine(bool fine) { if (fine_ != fine) { fine_ = fine; update(); } }
    void turn(double u) { if (u != drawn_) { drawn_ = u; update(QRect(width() - 26, 0, 26, 26)); } }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        QFrame::paintEvent(event);
        if (!fine_ || drawn_ <= 0) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        motion::drawCheck(p, QPointF(width() - 14, 13), .8, drawn_, QColor("#69efc5"));
    }
    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton && rect().contains(event->position().toPoint()) && onClick) onClick();
    }
    void keyPressEvent(QKeyEvent* event) override
    {
        if ((event->key() == Qt::Key_Space || event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) && onClick) onClick();
        else QFrame::keyPressEvent(event);
    }

private:
    bool fine_{};
    double drawn_{1};
};

class Doctor final : public QWidget {
public:
    explicit Doctor(QWidget* parent) : QWidget(parent)
    {
        setObjectName("pgn-doctor");
        setStyleSheet(dataPanelStyle() +
                      "QFrame#pgn-doctor-hero{background:#061b22;border:1px solid #174b56;border-radius:12px;}"
                      "QFrame[pgnDoctorGroup=\"true\"]{background:#061b22;border:1px solid #174b56;border-radius:10px;}"
                      // The checks lie on their card: no darker square of their own.
                      "QFrame[pgnDoctorGroup=\"true\"]>QWidget,QFrame[pgn_state]{background:transparent;}"
                      "QFrame[pgnDoctorStrip=\"true\"]{background:#0a2830;border:1px solid #174b56;border-radius:8px;}"
                      "QFrame[pgnDoctorStrip=\"true\"]:hover,QFrame[pgnDoctorStrip=\"true\"]:focus{border-color:#69efc5;}"
                      "QToolButton{background:transparent;color:#e8fffb;border:0;font-weight:600;text-align:left;padding:4px;}"
                      "QLabel#pgn-doctor-title{color:#e8fffb;font-size:20px;font-weight:700;}"
                      "QLabel#pgn-doctor-caption{font-size:11px;font-weight:700;letter-spacing:1px;}"
                      "QLabel#pgn-doctor-meta{color:#8fb9bd;}");
        auto* outer = new QVBoxLayout(this);
        outer->setContentsMargins(0, 0, 0, 0);
        auto* scroll = new QScrollArea(this);
        scroll->setObjectName("pgn-doctor-scroll");
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        outer->addWidget(scroll);
        auto* page = new QWidget;
        scroll->setWidget(page);
        auto* box = new QVBoxLayout(page);
        box->setContentsMargins(14, 14, 14, 14);
        box->setSpacing(12);

        hero = new QFrame;
        hero->setObjectName("pgn-doctor-hero");
        auto* heroBox = new QHBoxLayout(hero);
        heroBox->setContentsMargins(16, 14, 16, 14);
        ring = new Ring(hero);
        ring->setObjectName("pgn-doctor-ring");
        ring->setAttribute(Qt::WA_TranslucentBackground);
        ring->setStyleSheet("background:transparent;");  // no dark square around the ring
        heroBox->addWidget(ring, 0, Qt::AlignTop);
        auto* words = new QVBoxLayout;
        caption = label("pgn-doctor-caption");
        title = label("pgn-doctor-title");
        sentence = label("pgn-doctor-sentence");
        meta = label("pgn-doctor-meta");
        for (auto* l : {caption, title, sentence, meta}) words->addWidget(l);
        auto* acts = new QHBoxLayout;
        primary = button("pgn-doctor-primary", "");
        run = button("pgn-doctor-run", "Run all checks again");
        copy = button("pgn-doctor-copy", "Copy report for Discord");
        for (auto* b : {primary, run, copy}) acts->addWidget(b);
        acts->addStretch();
        words->addLayout(acts);
        notice = label("pgn-doctor-notice");
        notice->setStyleSheet("color:#69efc5;font-size:11px;");
        notice->hide();
        words->addWidget(notice);
        heroBox->addLayout(words, 1);
        box->addWidget(hero);
        connect(primary, &QPushButton::clicked, this, [this] { act(primaryAction); });
        connect(run, &QPushButton::clicked, this, [this] { asked = true; if (runAgain) runAgain(); });
        ring->filling().onStep = [this] { ring->update(); turnCards(); };
        ring->filling().onDone = [this] { ring->update(); turnCards(); };
        // Horizon runs the checks in another thread, and says here while it does.
        new LoadingOutline(run, [this] { return property("pgn_reading").toBool() ? QStringLiteral("Running checks\u2026") : QString{}; });
        connect(copy, &QPushButton::clicked, this, [this] { if (copyReport) copyReport(); });

        auto* strip = new QHBoxLayout;
        strip->setSpacing(6);
        for (auto g : groups) {
            auto* cell = new StripCard;
            cell->onClick = [this, g] { show(g); };
            cell->setToolTip("Go to these checks");
            cell->setAccessibleName(QStringLiteral("%1: go to these checks").arg(pgn::diagnostics::checkGroupName(g)));
            cell->setProperty("pgnDoctorStrip", true);
            cell->setObjectName("pgn-doctor-strip-" + groupKey(g));
            auto* l = new QVBoxLayout(cell);
            l->setContentsMargins(8, 5, 8, 5);
            auto* name = new QLabel(pgn::diagnostics::checkGroupName(g));
            name->setStyleSheet("color:#8fb9bd;font-size:11px;");
            name->setContentsMargins(0, 0, 16, 0);  // the check mark is drawn there
            auto* value = new QLabel;
            value->setObjectName("pgn-doctor-strip-value-" + groupKey(g));
            value->setWordWrap(true);  // the counts are words now ("2 of 4 OK · 1 problem"): two lines in a narrow card
            l->addWidget(name);
            l->addWidget(value);
            stripValues.insert(g, value);
            cards.insert(g, cell);
            strip->addWidget(cell, 1);
        }
        box->addLayout(strip);

        // Two columns that each follow their own length: a folded group leaves no hole beside an open one.
        auto* columns = new QHBoxLayout;
        columns->setSpacing(12);
        QVBoxLayout* sides[2]{};
        for (auto*& side : sides) {
            side = new QVBoxLayout;
            side->setSpacing(12);
            columns->addLayout(side, 1);
        }
        for (int i = 0; i < groups.size(); ++i) {
            const auto g = groups[i];
            auto* frame = new QFrame;
            frame->setProperty("pgnDoctorGroup", true);
            frame->setObjectName("pgn-doctor-group-" + groupKey(g));
            auto* l = new QVBoxLayout(frame);
            l->setContentsMargins(10, 6, 10, 8);
            auto* head = new QToolButton;
            head->setObjectName("pgn-doctor-group-head-" + groupKey(g));
            head->setCheckable(true);
            head->setToolButtonStyle(Qt::ToolButtonTextOnly);
            auto* body = new openPart::Panel;  // an opened group stands out from the closed ones around it
            body->setObjectName("pgn-doctor-group-body-" + groupKey(g));
            auto* rows = new QVBoxLayout(body);
            rows->setContentsMargins(13, 10, 10, 12);
            rows->setSpacing(6);
            l->addWidget(head);
            l->addWidget(body);
            connect(head, &QToolButton::toggled, body, [this, g, body](bool open) {
                body->setVisible(open && body->layout()->count() > 0);  // nothing to open before the first result
                if (!painting) chosen.insert(g, open);
            });
            heads.insert(g, head);
            bodies.insert(g, body);
            sides[i % 2]->addWidget(frame);
        }
        for (auto* side : sides) side->addStretch();
        box->addLayout(columns);
        box->addStretch();
        present({}, {}, 0);
    }

    void refresh() { present(checks, lastRole, lastCheckedAt); }

    void present(const QList<Check>& list, const QString& role, qint64 checkedAt)
    {
        // A result the reader asked for, or one that is not the same as before: only this is an event.
        const auto counted = countChecks(checks);
        const auto countedNow = countChecks(list);
        const bool other = counted.ok != countedNow.ok || counted.watch != countedNow.watch || counted.problem != countedNow.problem || counted.waiting != countedNow.waiting || counted.notMeasured != countedNow.notMeasured;
        const bool news = !checks.isEmpty() && !list.isEmpty() && checkedAt != lastCheckedAt && (std::exchange(asked, false) || other);
        checks = list;
        lastRole = role;
        lastCheckedAt = checkedAt;
        const auto n = countChecks(list);
        const auto h = doctorHeadline(list);
        const QHash<QString, QString> tones{{"green", "#69efc5"}, {"amber", "#ffad4a"}, {"red", "#ff6474"}, {"grey", "#c0c0c0"}};
        caption->setText(h.caption.toUpper());
        caption->setStyleSheet("color:" + tones.value(h.tone) + ";");
        title->setText(h.title);
        sentence->setText(h.sentence);
        meta->setText(doctorMeta(list, role, checkedAt, QDateTime::currentMSecsSinceEpoch()));
        ring->set(n, n.problem ? QString::number(n.problem) + " ✕" : QStringLiteral("%1 ✓").arg(n.ok));
        setProperty("pgn_doctor_tone", h.tone);
        setProperty("pgn_doctor_title", h.title);
        setProperty("pgn_doctor_problems", n.problem);
        primaryAction = h.action;
        primary->setText(doctorActionLabel(h.action));
        primary->setVisible(!h.action.isEmpty() && actions.contains(h.action));
        run->setVisible(bool(runAgain));
        copy->setVisible(bool(copyReport));

        painting = true;
        for (auto g : groups) {
            stripValues[g]->setText(doctorGroupSummary(list, g));
            auto* body = bodies[g];
            qDeleteAll(body->findChildren<QFrame*>(QString(), Qt::FindDirectChildrenOnly));
            int ok = 0, all = 0;
            bool trouble = false;
            for (const auto& c : list) {
                if (c.group != g) continue;
                ++all;
                ok += c.state == CheckState::Ok;
                trouble |= c.state == CheckState::Problem || c.state == CheckState::Watch || c.state == CheckState::Waiting;
                body->layout()->addWidget(row(c));
            }
            cards[g]->setFine(all > 0 && ok == all);
            heads[g]->setText(QStringLiteral("%1   %2").arg(pgn::diagnostics::checkGroupName(g), doctorGroupSummary(list, g)));
            // Open where something is not right, unless the reader chose otherwise.
            const bool open = chosen.contains(g) ? chosen.value(g) : trouble || all == 0;
            heads[g]->setChecked(open);
            body->setVisible(open && all > 0);
        }
        painting = false;
        if (news) ring->fill();
    }

    QMap<QString, std::function<void()>> actions;
    std::function<void()> runAgain, copyReport;
    QLabel* notice{};

protected:
    bool event(QEvent* event) override
    {
        if (event->type() == QEvent::DynamicPropertyChange && static_cast<QDynamicPropertyChangeEvent*>(event)->propertyName() == "pgn_reading") ring->running(property("pgn_reading").toBool() && asked);
        return QWidget::event(event);
    }

private:
    // The groups are checked one after the other, while the ring fills.
    void turnCards()
    {
        const auto& fill = ring->filling();
        for (int i = 0; i < groups.size(); ++i) cards[groups[i]]->turn(motion::part(fill.at(), (i + 1.) / (groups.size() + 3), (i + 2.5) / (groups.size() + 3)));
    }
    // From a card of the strip to its checks, opened.
    void show(CheckGroup g)
    {
        heads[g]->setChecked(true);
        layout()->activate();
        if (auto* scroll = findChild<QScrollArea*>("pgn-doctor-scroll"))
            QTimer::singleShot(0, scroll, [scroll, frame = heads[g]->parentWidget()] {
                scroll->ensureWidgetVisible(frame, 0, scroll->viewport()->height());
                scroll->verticalScrollBar()->setValue(frame->mapTo(scroll->widget(), QPoint()).y() - 12);
            });
        heads[g]->setFocus(Qt::OtherFocusReason);
    }
    QLabel* label(const char* name)
    {
        auto* l = new QLabel;
        l->setObjectName(name);
        l->setWordWrap(true);
        l->setTextFormat(Qt::PlainText);
        return l;
    }
    QPushButton* button(const char* name, const QString& text)
    {
        auto* b = new QPushButton(text);
        b->setObjectName(name);
        return b;
    }
    void act(const QString& id)
    {
        const auto it = actions.find(id);
        if (it != actions.end() && *it) (*it)();
    }

    QFrame* row(const Check& c)
    {
        auto* frame = new QFrame;
        frame->setObjectName("pgn-doctor-check-" + c.id);
        frame->setProperty("pgn_state", QString::fromLatin1(pgn::diagnostics::checkStateName(c.state)));
        auto* line = new QHBoxLayout(frame);
        line->setContentsMargins(0, 2, 0, 2);
        auto* symbol = new QLabel(doctorSymbol(c.state));
        symbol->setFixedWidth(16);
        symbol->setStyleSheet("color:" + doctorColor(c.state) + ";font-weight:700;");
        auto* id = new QLabel(c.id);
        id->setFixedWidth(52);
        id->setStyleSheet("color:#7d9aa0;font-size:11px;");
        auto* words = new QVBoxLayout;
        auto* what = label("");
        what->setText(c.title);
        what->setStyleSheet("color:#e8fffb;");
        auto* evidence = label("");
        evidence->setObjectName("pgn-doctor-evidence-" + c.id);
        QString text = doctorText(c.evidence);
        if (c.state == CheckState::Waiting && !c.dependsOn.isEmpty())
            text += (text.isEmpty() ? QString{} : QStringLiteral(" ")) +
                    QStringLiteral("Consequence of %1: fix it first; this line then checks itself again.").arg(c.dependsOn);
        evidence->setText(text);
        evidence->setStyleSheet("color:#a8cfd2;font-size:11px;");
        words->addWidget(what);
        words->addWidget(evidence);
        if (!c.action.isEmpty() && actions.contains(c.action)) {
            auto* actionButton = new QPushButton(doctorActionLabel(c.action));
            actionButton->setObjectName("pgn-doctor-action-" + c.id);
            const auto actionId = c.action;
            connect(actionButton, &QPushButton::clicked, this, [this, actionId] { act(actionId); });
            auto* buttons = new QHBoxLayout;
            buttons->addWidget(actionButton);
            buttons->addStretch();
            words->addLayout(buttons);
        }
        line->addWidget(symbol, 0, Qt::AlignTop);
        line->addWidget(id, 0, Qt::AlignTop);
        line->addLayout(words, 1);
        return frame;
    }

    QFrame* hero{};
    Ring* ring{};
    QLabel *caption{}, *title{}, *sentence{}, *meta{};
    QPushButton *primary{}, *run{}, *copy{};
    QString primaryAction;
    QMap<CheckGroup, QLabel*> stripValues;
    QMap<CheckGroup, StripCard*> cards;
    bool asked{};
    QMap<CheckGroup, QToolButton*> heads;
    QMap<CheckGroup, QWidget*> bodies;
    QMap<CheckGroup, bool> chosen;
    bool painting = false;
    QList<Check> checks;
    QString lastRole;
    qint64 lastCheckedAt = 0;
};

} // namespace

QWidget* createDiagnosticDoctorView(QWidget* parent) { return new Doctor(parent); }

void presentDiagnosticChecks(QWidget* view, const QList<pgn::diagnostics::Check>& checks, const QString& role, qint64 checkedAtMs)
{
    if (auto* d = dynamic_cast<Doctor*>(view)) d->present(checks, role, checkedAtMs);
}

void setDiagnosticDoctorActions(QWidget* view, const QMap<QString, std::function<void()>>& actions)
{
    if (auto* d = dynamic_cast<Doctor*>(view)) {
        d->actions = actions;
        d->refresh();
    }
}

void setDiagnosticDoctorNotice(QWidget* view, const QString& text)
{
    if (auto* d = dynamic_cast<Doctor*>(view)) {
        d->notice->setText(text);
        d->notice->setVisible(!text.isEmpty());
    }
}

void setDiagnosticDoctorCallbacks(QWidget* view, std::function<void()> runAgain, std::function<void()> copyReport)
{
    if (auto* d = dynamic_cast<Doctor*>(view)) {
        d->runAgain = std::move(runAgain);
        d->copyReport = std::move(copyReport);
        d->refresh();
    }
}

} // namespace pgn::ui
