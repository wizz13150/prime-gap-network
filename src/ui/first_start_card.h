#pragma once
// After the assistant of a first start, a small card follows the last steps in the main window (Alex, 24 Dec 2026, model
// 47A): the node is joined, the wallet is open, the name is chosen, mining works or was left off. Every check comes from
// what Horizon already shows elsewhere, read once a second while the card is there, and never from an elapsed time.
// It lies inside the workspace, so it cannot cover the header, the footer or, checked at each placing, a tab bar. It never
// takes the keyboard; a click closes it. When a step takes long, the card folds into one line that says which one.
#include "app/horizon_first_run.h"
#include "ui/render/launch_thread.h"

#include <QElapsedTimer>
#include <QEvent>
#include <QFontMetrics>
#include <QJsonObject>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QRegularExpression>
#include <QStackedWidget>
#include <QTabBar>
#include <QTimer>
#include <QToolButton>
#include <functional>

namespace pgn::ui {
struct FirstStartFacts {
    LaunchThread::Step node, wallet, name, mining;
    QList<LaunchThread::Step> steps() const { return {node, wallet, name, mining}; }
};

// The real state of the four steps, from the widgets and settings that hold it.
inline FirstStartFacts readFirstStart(const QWidget* window, const QWidget* canvas, const QWidget* walletView, bool fullNode, const QSettings& settings)
{
    using State = LaunchThread::State;
    FirstStartFacts facts;

    // The node: the light of WALLET says that a verified answer is fresh; the footer gives the heights.
    const auto* wallet = window->findChild<QWidget*>("pgn-primary-wallet-tab");
    const auto* status = window->findChild<QLabel*>("pgn-global-network-status");
    static const QRegularExpression heights(QStringLiteral("CHAIN HEIGHT (\\d+)(?: / (\\d+))?"));
    const auto line = status ? status->text() : QString{};
    const auto height = heights.match(line);
    facts.node.name = fullNode ? QStringLiteral("Your node") : QStringLiteral("Network");
    if (wallet && wallet->property("pgn_core_online").toBool()) {
        const auto at = height.captured(1), last = height.captured(2);
        facts.node.state = State::Done;
        facts.node.says = at.isEmpty() ? QStringLiteral("Connected")
                          : !fullNode ? QStringLiteral("Connected at block %1").arg(at)
                          : last.isEmpty() ? QStringLiteral("%1 blocks checked").arg(at)
                                           : QStringLiteral("Joined, checking block %1 of %2").arg(at, last);
    } else {
        const bool unavailable = line.contains(QStringLiteral("UNAVAILABLE"));
        facts.node.state = unavailable ? State::Noted : State::Running;
        facts.node.says = unavailable ? QStringLiteral("No connection yet, trying again") : fullNode ? QStringLiteral("Starting…") : QStringLiteral("Connecting…");
    }

    // The wallet: it gave its balance or its address.
    const auto* account = window->findChild<QWidget*>("pgn-wallet-account");
    const auto* profile = window->findChild<QWidget*>("pgn-public-profile");
    const bool open = (account && account->property("pgn_wallet_account_observed").toBool()) ||
                      (profile && !profile->property("pgn_public_audit_address").toString().isEmpty());
    const bool setup = walletView && walletView->property("pgn_wallet_setup_required").toBool();
    facts.wallet = {QStringLiteral("Your wallet"), open ? QStringLiteral("Ready") : setup ? QStringLiteral("Choose or create it in WALLET") : QStringLiteral("Opening…"),
                    open ? State::Done : setup ? State::Noted : State::Running};

    // The name: chosen, or left empty on purpose in the assistant.
    const auto name = settings.value("public/profileName").toString().trimmed();
    const bool none = name.isEmpty() || name == QStringLiteral("PGN"), taken = !none && publicNameTaken(settings);
    facts.name = {QStringLiteral("Your name"), taken ? QStringLiteral("Taken, choose another in PROFILE") : none ? QStringLiteral("None, you can add one in PROFILE") : name,
                  taken ? State::Noted : State::Done};

    // Mining: searching now, or off because nobody asked for it.
    const auto phase = canvas->property("pgn_worker_stream_phase").toString(), stage = canvas->property("pgn_local_runtime_stage").toString();
    const bool on = canvas->property("pgn_network_desired_on").toBool(), asked = settings.value(app::first_run_key::autoMinePending, false).toBool();
    auto card = canvas->property("pgn_card_names").toJsonObject().value(canvas->property("pgn_managed_source_device").toString().toLower()).toString();
    card.remove(QStringLiteral("NVIDIA ")).remove(QStringLiteral("GeForce "));
    if (card.isEmpty()) card = QStringLiteral("Your graphics card");
    facts.mining.name = QStringLiteral("Mining");
    if (on && phase == QStringLiteral("Searching")) facts.mining = {facts.mining.name, QStringLiteral("%1 is searching").arg(card), State::Done};
    else if (!on && !asked) facts.mining = {facts.mining.name, QStringLiteral("Off, start it when you like"), State::Done};
    else if (!stage.isEmpty() && stage != QStringLiteral("ready") && stage != QStringLiteral("preparing") && stage != QStringLiteral("waiting_wallet"))
        facts.mining = {facts.mining.name, canvas->property("pgn_local_runtime_status").toString(), State::Noted};
    else if (phase == QStringLiteral("Needs attention")) facts.mining = {facts.mining.name, QStringLiteral("Needs your attention, see PGN"), State::Noted};
    else facts.mining = {facts.mining.name, on ? QStringLiteral("Starting %1…").arg(card) : QStringLiteral("Waiting to start…"), State::Running};
    return facts;
}

class FirstStartCard final : public QWidget {
public:
    using Read = std::function<FirstStartFacts()>;
    // A test shortens these.
    static inline int ReadMs = 1000, FoldMs = 90000, GoodbyeMs = 5000, SureMs = 5000;

    FirstStartCard(QStackedWidget* workspace, bool fullNode, Read read) : QWidget(workspace), workspace_(workspace), read_(std::move(read))
    {
        setObjectName("pgn-first-start-card");
        setAccessibleName(QStringLiteral("First start"));
        setFocusPolicy(Qt::NoFocus);
        setStyleSheet("QWidget#pgn-first-start-card{background:transparent;border:0;}");  // the panels give plain widgets a dark square
        setCursor(Qt::PointingHandCursor);
        setToolTip(QStringLiteral("Click to close"));
        words_ = fullNode ? QStringLiteral("Starting your node, your wallet and mining") : QStringLiteral("Starting your wallet and mining");
        title_ = new QLabel(words_, this);
        title_->setObjectName("pgn-first-start-title");
        title_->setAttribute(Qt::WA_TransparentForMouseEvents);
        tint(QColor("#e8fffb"));
        thread_ = new LaunchThread(this, QColor("#061b22"));
        thread_->setAttribute(Qt::WA_TransparentForMouseEvents);
        close_ = new QToolButton(this);
        close_->setObjectName("pgn-first-start-close");
        close_->setText(QStringLiteral("×"));
        close_->setAccessibleName(QStringLiteral("Close"));
        close_->setFocusPolicy(Qt::NoFocus);
        close_->setStyleSheet("QToolButton{border:0;background:transparent;color:#81aeb7;font:16px 'Segoe UI';}QToolButton:hover{color:#e8fffb;}");
        connect(close_, &QToolButton::clicked, this, [this] { leave(); });
        hide();
        workspace->installEventFilter(this);
        connect(workspace, &QStackedWidget::currentChanged, this, [this] { hide(); placeSoon(); });
        clock_.setInterval(ReadMs);
        connect(&clock_, &QTimer::timeout, this, [this] { look(); });
        goodbye_.setSingleShot(true);
        goodbye_.setInterval(GoodbyeMs);
        // Nothing goes away under the mouse.
        connect(&goodbye_, &QTimer::timeout, this, [this] { if (underMouse()) goodbye_.start(); else leave(); });
        clock_.start();
    }
    LaunchThread* thread() const { return thread_; }
    bool folded() const { return folded_; }
    bool resting() const { return !clock_.isActive() && !goodbye_.isActive(); }

    // One reading: the four steps as they are now.
    void look()
    {
        if (left_ || !read_ || !workspace_->isVisible()) return;
        auto steps = read_().steps();
        // Between a request to mine and the first word of the miner, "off" is not a choice yet.
        auto& mining = steps[3];
        const bool off = mining.state == LaunchThread::State::Done && mining.says.startsWith(QStringLiteral("Off"));
        if (!off) off_.invalidate();
        else {
            if (!off_.isValid()) off_.start();
            if (off_.elapsed() < SureMs) mining = {mining.name, QStringLiteral("Checking…"), LaunchThread::State::Running};
        }
        if (thread_->steps().isEmpty()) { thread_->setSteps(steps); since_.start(); }
        else for (int i = 0; i < steps.size(); ++i) thread_->set(i, steps[i].state, steps[i].says);
        int waiting = -1;
        for (int i = 0; i < steps.size(); ++i)
            if (steps[i].state != LaunchThread::State::Done && (waiting < 0 || (steps[i].state == LaunchThread::State::Noted && steps[waiting].state != LaunchThread::State::Noted))) waiting = i;
        if (waiting < 0) { if (!goodbye_.isActive()) goodbye_.start(); }
        else goodbye_.stop();
        folded_ = folded_ || (waiting >= 0 && since_.hasExpired(FoldMs));
        const auto text = !folded_ ? words_ : waiting < 0 ? QStringLiteral("Everything is ready")
                                                         : steps[waiting].name + QStringLiteral(" · ") + steps[waiting].says;
        tint(!folded_ ? QColor("#e8fffb") : waiting < 0 ? QColor("#69efc5") : steps[waiting].state == LaunchThread::State::Noted ? QColor("#ffbd69") : QColor("#ffd46b"));
        title_->setText(QFontMetrics(title_->font()).elidedText(text, Qt::ElideRight, Width - 28 - 40));
        title_->setAccessibleName(text);
        place();
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == workspace_ && event->type() == QEvent::Resize) placeSoon();
        return false;
    }
    void mouseReleaseEvent(QMouseEvent* event) override { if (rect().contains(event->position().toPoint())) leave(); }
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor("#256573"), 1));
        p.setBrush(QColor("#061b22"));
        p.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 12, 12);
    }

private:
    static constexpr int Width = 432, Head = 44;
    void tint(const QColor& color)
    {
        if (color == tint_) return;
        tint_ = color;
        title_->setStyleSheet(QStringLiteral("font:600 14px 'Segoe UI';color:%1;background:transparent;border:0;").arg(color.name()));
        title_->ensurePolished();
    }
    void leave()
    {
        if (std::exchange(left_, true)) return;
        clock_.stop();
        goodbye_.stop();
        hide();
        deleteLater();
    }
    // A page that has just been shown lays out its own bars first.
    void placeSoon() { QTimer::singleShot(0, this, [this] { place(); }); }
    // Bottom right, above the bar of the current ticket; hidden while there is no room without covering a tab bar.
    void place()
    {
        if (left_ || thread_->steps().isEmpty()) return;
        thread_->setVisible(!folded_);
        const int tall = folded_ ? Head : Head + thread_->height() + 10;
        QRect at(workspace_->width() - Width - 16, workspace_->height() - tall - 16, Width, tall);
        const auto placed = [this](const QWidget* widget) { return QRect(widget->mapTo(workspace_, QPoint(0, 0)), widget->size()); };
        if (const auto* rail = workspace_->findChild<QWidget*>("pgn-ticket-progress-rail"); rail && rail->isVisibleTo(workspace_) && placed(rail).intersects(at))
            at.moveBottom(placed(rail).top() - 12);
        bool room = at.left() >= 16 && at.top() >= 16;
        for (const auto* bar : workspace_->findChildren<QTabBar*>())
            if (bar->isVisibleTo(workspace_) && placed(bar).intersects(at)) room = false;
        if (geometry() != at) {
            setGeometry(at);
            title_->setGeometry(20, 0, Width - 20 - 44, Head);
            close_->setGeometry(Width - 40, 6, 32, 32);
            thread_->setGeometry(20, Head, Width - 40, thread_->height());
        }
        setVisible(room);
        if (room) raise();
    }
    QStackedWidget* workspace_;
    Read read_;
    QString words_;
    QColor tint_;
    QLabel* title_{};
    LaunchThread* thread_{};
    QToolButton* close_{};
    QTimer clock_{this}, goodbye_{this};
    QElapsedTimer since_, off_;
    bool folded_{}, left_{};
};
}
