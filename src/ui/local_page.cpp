#include "ui/local_page.h"

#include <QCoreApplication>
#include <QDir>
#include <QStandardPaths>
#include <QTimer>
#include <utility>
#ifdef Q_OS_WIN
#include "ui/audit3d/audit_native_surface.h"
#define PGN_WEB_PAGE 1
#elif defined(Q_OS_LINUX)
#include "ui/web/pages.h"
#define PGN_WEB_PAGE 1
#endif

namespace pgn::ui {
namespace {

class WebPage final : public LocalPage {
public:
    explicit WebPage(QString file) : file_(std::move(file))
    {
#ifdef PGN_WEB_PAGE
#ifdef Q_OS_WIN
        widget_ = surface_ = new audit3d::Surface(this);
#else
        surface_ = web::createAuditSurface(this);
        if (!surface_) return;
        widget_ = surface_->widget();
#endif
        surface_->onReady = [this] { if (onReady) onReady(); };
        surface_->onError = [this](const QString& error) { if (onError) onError(error); };
        surface_->onAtlas = [this](const QJsonObject& asked) { if (onCommand) onCommand(asked); };
        setFocusProxy(widget_);
#endif
    }
    ~WebPage() override
    {
#ifdef PGN_WEB_PAGE
        if (surface_) {
            surface_->onReady = {};
            surface_->onError = {};
            surface_->onAtlas = {};
        }
#endif
    }
    QSize minimumSizeHint() const override { return {0, 0}; }

    void start() override
    {
        if (std::exchange(started_, true)) return;
#ifdef PGN_WEB_PAGE
        if (surface_) {
            const QDir root(QCoreApplication::applicationDirPath());
            surface_->start(root.filePath("assets/audit-animation.rcc"),
                QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)).filePath("audit3d-v1"),
                root.filePath("WebView2Loader.dll"), file_);
            return;
        }
#endif
        QTimer::singleShot(0, this, [this] { if (onError) onError(QStringLiteral("This system has no web component.")); });
    }
    void present(const QJsonObject& packet) override
    {
#ifdef PGN_WEB_PAGE
        if (surface_) surface_->present(packet);
#else
        Q_UNUSED(packet);
#endif
    }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QWidget::resizeEvent(event);
#ifdef PGN_WEB_PAGE
        if (widget_) widget_->setGeometry(rect());
#endif
    }

private:
    QString file_;
    bool started_{};
#ifdef Q_OS_WIN
    audit3d::Surface* surface_{};
#elif defined(Q_OS_LINUX)
    web::AuditSurface* surface_{};
#endif
#ifdef PGN_WEB_PAGE
    QWidget* widget_{};
#endif
};

} // namespace

LocalPage* webPage(const QString& file) { return new WebPage(file); }

} // namespace pgn::ui
