#include "ui/web/pages.h"

#include <QFile>
#include <QJsonDocument>
#include <utility>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineScript>
#include <QWebEngineScriptCollection>
#include <QWebEngineSettings>
#include <QWebEngineUrlRequestInfo>
#include <QWebEngineUrlRequestInterceptor>
#include <QWebEngineView>
#include "ui/audit3d/page_bubble.h"

namespace pgn::web {
namespace {
const QUrl lensUrl(QStringLiteral("qrc:/number-lens.html"));
const QString lensMessage(QStringLiteral("pgn-number-lens:message:"));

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
    std::function<void(QJsonObject)> message;

protected:
    bool acceptNavigationRequest(const QUrl& url, NavigationType, bool mainFrame) override {
        return !mainFrame || url.adjusted(QUrl::RemoveFragment) == lensUrl;
    }

    void javaScriptConsoleMessage(JavaScriptConsoleMessageLevel, const QString& text,
                                  int, const QString& source) override {
        if (QUrl(source).adjusted(QUrl::RemoveFragment) != lensUrl || !text.startsWith(lensMessage) || !message)
            return;
        if (text.size() > lensMessage.size() + 32768) {  // the limit of Windows: the page never goes past it
            qWarning("Number Lens: a message of %lld characters was refused", static_cast<long long>(text.size()));
            return;
        }
        const auto json = QJsonDocument::fromJson(text.mid(lensMessage.size()).toUtf8()).object();
        if (!json.isEmpty()) message(json);
    }
};

class BrowserLens final : public LensSurface {
public:
    BrowserLens(QWidget* parent, LensCallbacks callbacks) : view_(new QWebEngineView(parent)) {
        auto* profile = new QWebEngineProfile(parent);
        profile->setUrlRequestInterceptor(new LensRequests(profile));
        page_ = new LensPage(profile, parent);
        page_->setBackgroundColor(QColor(3, 20, 27));  // white until the page is drawn otherwise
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
                if (typeof message === 'string')
                    console.info('pgn-number-lens:message:' + message);
            }};
        )JS") + QString::fromUtf8(pgn::ui::PageBubble) + "\n//# sourceURL=qrc:/number-lens.html");
        page_->scripts().insert(bridge);
        page_->message = [receive = std::move(callbacks.onMessage)](const QJsonObject& message) {
            if (message.value("event") != "ready") receive(message);
        };
        QObject::connect(page_, &QWebEnginePage::loadFinished, parent, [ready = std::move(callbacks.onReady)](bool loaded) {
            if (loaded) ready();
        });
        view_->setPage(page_);
    }

    ~BrowserLens() override { delete page_; }

    QWidget* widget() override { return view_; }
    void start() override { view_->setUrl(lensUrl); }
    void runJavaScript(const QString& call) override { page_->runJavaScript(call); }
    QByteArray pageBytes() const override {
        QFile page(QStringLiteral(":/number-lens.html"));
        return page.open(QIODevice::ReadOnly) ? page.readAll() : QByteArray{};
    }

private:
    QWebEngineView* view_{};
    LensPage* page_{};
};
}

std::unique_ptr<LensSurface> makeLensSurface(QWidget* parent, LensCallbacks callbacks) {
    return std::make_unique<BrowserLens>(parent, std::move(callbacks));
}

}
