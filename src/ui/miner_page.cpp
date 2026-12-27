#include "ui/miner_page.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QPixmap>
#include <QStandardPaths>
#ifdef Q_OS_WIN
#include "ui/audit3d/audit_native_surface.h"
#elif defined(Q_OS_LINUX)
#include "ui/web/pages.h"
#endif
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
#define PGN_MINER_PAGE 1
#endif

namespace pgn::ui {

#ifdef PGN_MINER_PAGE
struct MinerPage::Page {
#ifdef Q_OS_WIN
    explicit Page(QWidget* parent) : surface(new audit3d::Surface(parent)), widget(surface) {}
    audit3d::Surface* const surface;
#else
    explicit Page(QWidget* parent) : surface(web::createAuditSurface(parent)), widget(surface ? surface->widget() : nullptr) {}
    web::AuditSurface* const surface;
#endif
    QWidget* const widget; // owned by the page
};
#else
struct MinerPage::Page {};
#endif

// Out of sight and still alive: a hidden page would draw nothing, and the next row would open on the previous miner.
static constexpr int Away = -20000;

MinerPage::MinerPage(QWidget* parent) : MinerSheet(parent)
{
    setObjectName("pgn-miner-page");
#ifdef Q_OS_WIN
    // The window that cuts the page at the edges of the table is the only one of the tab to be native.
    setAttribute(Qt::WA_DontCreateNativeAncestors);
    setAttribute(Qt::WA_NativeWindow);
#endif
    setAutoFillBackground(true);
    auto ground = palette();
    ground.setColor(QPalette::Window, QColor("#071e27"));
    setPalette(ground);
    setGeometry(Away, 0, 1100, 521);
#ifdef PGN_MINER_PAGE
    page_ = std::make_unique<Page>(this);
    if (page_->surface) {
        page_->widget->setMinimumHeight(0);
        page_->widget->setObjectName("pgn-miner-web");
        page_->widget->setGeometry(rect());
        page_->surface->onReady = [this] {
            loaded_ = true;
            page_->surface->setPrewarming(false);
            if (onReady) onReady();
        };
        page_->surface->onError = [this](const QString& error) {
            setProperty("pgn_miner_error", error);
            if (loaded_) return;
            usable_ = false;
            page_->surface->setPrewarming(false);
            hide();
            if (onReady) onReady();
        };
        page_->surface->onAtlas = [this](const QJsonObject& command) {
            const auto action = command.value("action").toString();
            if (action == "framed") {
                if (covers_) setGeometry(parentWidget()->rect()), page_->widget->move(0, 0);
                return;
            }
            if (action == "undialog" && covers_) {
                // The sheet is still at its place in the page: only what is around it goes.
                setGeometry(seen_);
                page_->widget->move(-seen_.topLeft());
            }
            if (onCommand) onCommand(command);
        };
        return;
    }
#endif
    usable_ = false;
}

MinerPage::~MinerPage()
{
#ifdef PGN_MINER_PAGE
    if (page_->surface) {
        page_->surface->onReady = {};
        page_->surface->onError = {};
        page_->surface->onAtlas = {};
    }
#endif
}

void MinerPage::warm()
{
    if (std::exchange(started_, true)) return;
#ifdef PGN_MINER_PAGE
    if (page_->surface) {
        const QDir root(QCoreApplication::applicationDirPath());
        page_->surface->setPrewarming(true);
        page_->surface->start(root.filePath("assets/audit-animation.rcc"),
            QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)).filePath("audit3d-v1"),
            root.filePath("WebView2Loader.dll"), QStringLiteral("miner.html"));
        return;
    }
#endif
    if (onReady) onReady();
}

void MinerPage::present(const QJsonObject& packet)
{
#ifdef PGN_MINER_PAGE
    if (loaded_) page_->surface->present(packet);
#else
    Q_UNUSED(packet);
#endif
}

void MinerPage::place(const QRect& sheet, const QRect& seen)
{
    covers_ = false;
    sheet_ = sheet;
    seen_ = seen;
#ifdef PGN_MINER_PAGE
    if (!page_->widget) return;
    if (seen.isEmpty()) {
        move(Away, 0);
        return;
    }
    const QRect inside(sheet.topLeft() - seen.topLeft(), sheet.size());
    if (page_->widget->geometry() != inside) page_->widget->setGeometry(inside);
    if (geometry() != seen) setGeometry(seen);
    raise();
#endif
}

void MinerPage::cover(const QRect& sheet, const QRect& seen)
{
    if (!loaded_ || !parentWidget()) return;
    covers_ = true;
    sheet_ = sheet;
    seen_ = seen;
#ifdef PGN_MINER_PAGE
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    parentWidget()->grab().save(&buffer, "PNG", 80);
    const auto whole = parentWidget()->rect();
    page_->surface->present({{"frame", QJsonObject{{"image", "data:image/png;base64," + QString::fromLatin1(bytes.toBase64())},
        {"x", seen.x()}, {"y", seen.y()}, {"width", seen.width()}, {"height", seen.height()}, {"top", sheet.y() - seen.y()},
        {"wide", whole.width()}, {"high", whole.height()}}}});
    // The page takes the size of the tab behind the part in sight, which does not move; the rest follows once drawn.
    page_->widget->setGeometry(QRect(-seen.topLeft(), whole.size()));
#endif
}

}
