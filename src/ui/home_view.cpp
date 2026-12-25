#include "ui/home_view.h"

#include "ui/block_explorer_view.h"

#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLocale>
#include <QStandardPaths>
#include <QTimer>
#include <utility>
#ifdef Q_OS_WIN
#include "ui/audit3d/audit_native_surface.h"
#elif defined(PGN_LINUX_NUMBER_LENS)
#include "ui/audit3d/audit_linux_surface.h"
#endif
#if defined(Q_OS_WIN) || defined(PGN_LINUX_NUMBER_LENS)
#define PGN_HOME_PAGE 1
#endif

namespace pgn::ui {

HomeSummary::HomeSummary(QWidget* parent) : QWidget(parent)
{
    setObjectName("homeSummary");
    setAttribute(Qt::WA_StyledBackground);
    setStyleSheet(QStringLiteral("QWidget#homeSummary{background:#03141a;border-radius:5px;}"
        "QLabel{background:transparent;border:0;font-size:12px;color:#9fbec4;}"));
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(3, 0, 3, 0);
    layout->setSpacing(10);
    for (auto** label : {&mode_, &work_, &chain_, &age_}) layout->addWidget(*label = new QLabel(this));
    mode_->setStyleSheet(QStringLiteral("color:#69efc5;font-weight:600;"));
    chain_->setStyleSheet(QStringLiteral("color:#eefcf8;font-weight:600;"));
    layout->addStretch();
}

void HomeSummary::present(const HomeState& state, HomeMode mode)
{
    const auto number = [](qint64 value) { return QLocale::c().toString(value); };
    const bool mining = mode == HomeMode::Mining || (mode == HomeMode::Auto && state.mining);
    QStringList work, chain;
    if (mining) {
        if (!state.ticket.isEmpty()) work << QStringLiteral("Ticket ") + state.ticket;
        if (state.progress) work << QStringLiteral("%1%").arg(qRound(*state.progress * 100));
    } else if (state.peers) {
        work << (*state.peers == 1 ? QStringLiteral("1 peer") : number(*state.peers) + QStringLiteral(" peers"));
    }
    if (!state.chain.isEmpty()) chain << state.chain;
    if (state.height) chain << number(*state.height);
    const auto say = [](QLabel* label, const QString& text) { label->setText(text); label->setVisible(!text.isEmpty()); };
    say(mode_, mining ? QStringLiteral("Mining") : QStringLiteral("Full node"));
    say(work_, work.join(QStringLiteral(" · ")));
    say(chain_, chain.join(QStringLiteral(" · ")));
    say(age_, state.blockAge ? explorerDuration(*state.blockAge) : QString{});
}

#ifdef PGN_HOME_PAGE
struct HomeView::Page {
    explicit Page(QWidget* parent) : surface(new audit3d::Surface(parent)) {}
    audit3d::Surface* const surface; // owned by the view
};
#else
struct HomeView::Page {};
#endif

HomeView::HomeView(Actions actions, QWidget* parent) : QWidget(parent), actions_(std::move(actions))
{
    setObjectName("pgn-home-view");
    setAttribute(Qt::WA_StyledBackground);
    setStyleSheet(QStringLiteral("QWidget#pgn-home-view{background:#010b10;}"));
    message_ = new QLabel(this);
    message_->setObjectName("pgn-home-message");
    message_->setAlignment(Qt::AlignCenter);
    message_->setWordWrap(true);
    message_->setStyleSheet(QStringLiteral("color:#9fbec4;font-size:15px;background:transparent;"));
#ifdef PGN_HOME_PAGE
    page_ = std::make_unique<Page>(this);
    page_->surface->setObjectName("pgn-home-page");
    page_->surface->onReady = [this] {
        loaded_ = true;
        sent_ = {};
        quiet_ = true;
        if (!reading_.isEmpty()) present(std::exchange(reading_, {}));
    };
    page_->surface->onError = [this](const QString& error) {
        setProperty("pgn_home_error", error);
        // The page still shows its last reading after a passing fault; without one, say it in plain words.
        if (!loaded_) {
            message_->setText(QStringLiteral("Home cannot be shown on this computer.\nMining, Wallet and Social work as usual."));
            message_->setVisible(true);
            page_->surface->hide();
        }
        settled();
    };
    page_->surface->onAtlas = [this](const QJsonObject& command) {
        const auto action = command.value("action").toString();
        if (action == "open") {
            if (actions_.open) actions_.open(command.value("target").toString(), command.value("id").toString());
        } else if (action == "mode") {
            const auto value = command.value("value").toString();
            mode_ = value == "gpu" ? HomeMode::Mining : value == "node" ? HomeMode::FullNode : HomeMode::Auto;
            if (actions_.mode) actions_.mode(mode_);
        } else if (action == "refresh" && actions_.refresh) {
            actions_.refresh();
        }
    };
#endif
    message_->hide();
}

HomeView::~HomeView()
{
#ifdef PGN_HOME_PAGE
    page_->surface->onReady = {};
    page_->surface->onError = {};
    page_->surface->onAtlas = {};
#endif
}

void HomeView::start()
{
    if (std::exchange(started_, true)) return;
#ifdef PGN_HOME_PAGE
    const QDir root(QCoreApplication::applicationDirPath());
    page_->surface->start(root.filePath("assets/audit-animation.rcc"),
        QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)).filePath("audit3d-v1"),
        root.filePath("WebView2Loader.dll"), QStringLiteral("home.html"));
#else
    message_->setText(QStringLiteral("Home needs the web component of this system."));
    message_->show();
    settled();
#endif
}

void HomeView::settled()
{
#ifdef PGN_HOME_PAGE
    page_->surface->setPrewarming(false);
#endif
    if (auto ready = std::exchange(ready_, {})) ready();
}

void HomeView::warm(std::function<void()> ready)
{
    ready_ = std::move(ready);
#ifdef PGN_HOME_PAGE
    page_->surface->setPrewarming(true);
#endif
    start();
    if (loaded_) return settled();
    // The interface never waits long for its first page.
    QTimer::singleShot(4000, this, [this] { settled(); });
}

void HomeView::present(QJsonObject reading)
{
    reading_ = std::move(reading);
#ifdef PGN_HOME_PAGE
    if (!loaded_) return;
    auto packet = reading_;
    const auto chain = packet.value("chain");
    if (chain == sent_) packet.remove("chain");
    else sent_ = chain;
    if (quiet_) packet.insert("quiet", true);
    quiet_ = false;
    if (mode_ != HomeMode::Auto) packet.insert("mode", mode_ == HomeMode::Mining ? "gpu" : "node");
    page_->surface->present(packet);
    // The chain has answered: one more moment for the page to draw it.
    if (ready_ && packet.value("read").toBool()) QTimer::singleShot(120, this, [this] { settled(); });
#endif
}

void HomeView::setMode(HomeMode preference) { mode_ = preference; }

void HomeView::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    // What changed while the page was away is shown as it is now, without replaying it.
    quiet_ = true;
    start();
    if (onVisibility) onVisibility();
}
void HomeView::hideEvent(QHideEvent* event)
{
    QWidget::hideEvent(event);
    if (onVisibility) onVisibility();
}
void HomeView::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
#ifdef PGN_HOME_PAGE
    page_->surface->setGeometry(rect());
#endif
    message_->setGeometry(rect().adjusted(40, 0, -40, 0));
}
void HomeView::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange && onVisibility) onVisibility();
}
}
