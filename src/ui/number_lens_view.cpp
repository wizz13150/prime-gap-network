#include "ui/number_lens_view.h"

#include <QWidget>
#ifdef Q_OS_WIN
#include "ui/audit3d/audit_native_surface.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QPointer>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <utility>

namespace pgn::ui {
namespace {
class NumberLensView final : public QWidget {
public:
    NumberLensView(NumberLensRead read, QString assets, QWidget* parent)
        : QWidget(parent), read_(std::move(read)), assets_(std::move(assets)) {
        setObjectName("pgn-number-lens-views");
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        surface_ = new audit3d::Surface(this);
        surface_->onReady = [this] {
            ready_ = true;
            if (isVisible()) refresh();
        };
        surface_->onLensRefresh = [this] { refresh(); };
        layout->addWidget(surface_);
    }

protected:
    void showEvent(QShowEvent* event) override {
        QWidget::showEvent(event);
        if (!started_) {
            started_ = true;
            const auto profile = QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
                .filePath("number-lens-v1");
            const auto program = QDir(QCoreApplication::applicationDirPath());
            surface_->start(assets_, profile, program.filePath("WebView2Loader.dll"), "number-lens.html");
        } else if (ready_ && (!attempted_.isValid() || attempted_.hasExpired(20000))) {
            refresh();
        }
    }

private:
    void refresh() {
        if (!ready_ || busy_ || (attempted_.isValid() && !attempted_.hasExpired(1500))) return;
        attempted_.start();
        busy_ = true;
        surface_->presentNumberLens({{"status", "loading"}});
        const QPointer<NumberLensView> owner(this);
        read_([owner](QJsonObject view, QString error) {
            if (!owner) return;
            owner->busy_ = false;
            if (!error.isEmpty() || view.value("schema") != "PGN_TICKET_ATLAS_V1") {
                if (error.isEmpty()) error = QStringLiteral("Verified ticket registry unavailable");
                owner->surface_->presentNumberLens({{"status", "unavailable"}, {"error", error.left(300)}});
                return;
            }
            // The WebView needs aggregate occupancy only. CoreRuntime validated
            // the exact decimal bounds and anchor before delivering this view.
            view.remove("details");
            owner->surface_->presentNumberLens({{"status", "ready"}, {"atlas", view}});
        });
    }

    NumberLensRead read_;
    QString assets_;
    QElapsedTimer attempted_;
    audit3d::Surface* surface_{};
    bool started_{}, ready_{}, busy_{};
};
}

QWidget* createNumberLensViews(NumberLensRead read, QWidget* parent) {
    const QDir program(QCoreApplication::applicationDirPath());
    const auto assets = program.filePath("assets/number-lens.rcc");
    if (!QFileInfo(assets).isFile() || !read) return nullptr;
    return new NumberLensView(std::move(read), assets, parent);
}
}
#elif defined(PGN_LINUX_NUMBER_LENS)
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QPointer>
#include <QVBoxLayout>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineScript>
#include <QWebEngineScriptCollection>
#include <QWebEngineSettings>
#include <QWebEngineUrlRequestInfo>
#include <QWebEngineUrlRequestInterceptor>
#include <QWebEngineView>
#include <utility>

namespace pgn::ui {
namespace {
const QUrl lensUrl(QStringLiteral("qrc:/number-lens.html"));

class LensRequests final : public QWebEngineUrlRequestInterceptor {
public:
    using QWebEngineUrlRequestInterceptor::QWebEngineUrlRequestInterceptor;

    void interceptRequest(QWebEngineUrlRequestInfo& request) override {
        const auto url = request.requestUrl();
        if (url != lensUrl && url.scheme() != QStringLiteral("about") &&
            url.scheme() != QStringLiteral("data") && url.scheme() != QStringLiteral("blob"))
            request.block(true);
    }
};

class LensPage final : public QWebEnginePage {
public:
    using QWebEnginePage::QWebEnginePage;
    std::function<void()> refresh;

protected:
    bool acceptNavigationRequest(const QUrl& url, NavigationType, bool mainFrame) override {
        return !mainFrame || url.adjusted(QUrl::RemoveFragment) == lensUrl;
    }

    void javaScriptConsoleMessage(JavaScriptConsoleMessageLevel, const QString& message,
                                  int, const QString& source) override {
        if (QUrl(source).adjusted(QUrl::RemoveFragment) == lensUrl &&
            message == QStringLiteral("pgn-number-lens:refresh-atlas") && refresh)
            refresh();
    }
};

class LinuxNumberLensView final : public QWidget {
public:
    explicit LinuxNumberLensView(NumberLensRead read, QWidget* parent)
        : QWidget(parent), read_(std::move(read)) {
        setObjectName("pgn-number-lens-views");
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        view_ = new QWebEngineView(this);
        auto* profile = new QWebEngineProfile(this);
        profile->setUrlRequestInterceptor(new LensRequests(profile));
        page_ = new LensPage(profile, this);
        page_->settings()->setAttribute(QWebEngineSettings::LocalContentCanAccessFileUrls, false);
        page_->settings()->setAttribute(QWebEngineSettings::LocalContentCanAccessRemoteUrls, false);
        page_->settings()->setAttribute(QWebEngineSettings::JavascriptCanOpenWindows, false);
        QWebEngineScript bridge;
        bridge.setInjectionPoint(QWebEngineScript::DocumentCreation);
        bridge.setWorldId(QWebEngineScript::MainWorld);
        bridge.setRunsOnSubFrames(false);
        bridge.setSourceCode(QStringLiteral(R"JS(
            window.chrome = window.chrome || {};
            window.chrome.webview = {postMessage(message) {
                let event;
                try { event = JSON.parse(message).event; } catch { return; }
                if (event === 'refresh-atlas' || event === 'viewport-atlas')
                    console.info('pgn-number-lens:refresh-atlas');
            }};
            //# sourceURL=qrc:/number-lens.html
        )JS"));
        page_->scripts().insert(bridge);
        page_->refresh = [this] { refresh(); };
        connect(page_, &QWebEnginePage::loadFinished, this, [this](bool loaded) {
            ready_ = loaded;
            if (isVisible()) refresh();
        });
        view_->setPage(page_);
        layout->addWidget(view_);
    }

    ~LinuxNumberLensView() override { delete page_; }

protected:
    void showEvent(QShowEvent* event) override {
        QWidget::showEvent(event);
        if (!started_) {
            started_ = true;
            view_->setUrl(lensUrl);
        } else if (!attempted_.isValid() || attempted_.hasExpired(20000)) {
            refresh();
        }
    }

private:
    void present(QJsonObject packet) {
        const auto json = QString::fromUtf8(QJsonDocument(packet).toJson(QJsonDocument::Compact));
        page_->runJavaScript(QStringLiteral("window.pgnNumberLensApply?.(%1)").arg(json));
    }

    void refresh() {
        if (!ready_ || busy_ || (attempted_.isValid() && !attempted_.hasExpired(1500))) return;
        attempted_.start();
        busy_ = true;
        present({{"status", "loading"}});
        const QPointer<LinuxNumberLensView> owner(this);
        read_([owner](QJsonObject view, QString error) {
            if (!owner) return;
            owner->busy_ = false;
            if (!error.isEmpty() || view.value("schema") != "PGN_TICKET_ATLAS_V1") {
                if (error.isEmpty()) error = QStringLiteral("Verified ticket registry unavailable");
                owner->present({{"status", "unavailable"}, {"error", error.left(300)}});
                return;
            }
            view.remove("details");
            owner->present({{"status", "ready"}, {"atlas", view}});
        });
    }

    NumberLensRead read_;
    QElapsedTimer attempted_;
    QWebEngineView* view_{};
    LensPage* page_{};
    bool started_{}, ready_{}, busy_{};
};
}

QWidget* createNumberLensViews(NumberLensRead read, QWidget* parent) {
    if (!read) return nullptr;
    return new LinuxNumberLensView(std::move(read), parent);
}
}
#else
namespace pgn::ui {
QWidget* createNumberLensViews(NumberLensRead, QWidget*) { return nullptr; }
}
#endif
