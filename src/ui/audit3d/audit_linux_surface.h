#pragma once

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QResource>
#include <QTimer>
#include <QUuid>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineScript>
#include <QWebEngineScriptCollection>
#include <QWebEngineSettings>
#include <QWebEngineUrlRequestInfo>
#include <QWebEngineUrlRequestInterceptor>
#include <QWebEngineUrlRequestJob>
#include <QWebEngineUrlScheme>
#include <QWebEngineUrlSchemeHandler>
#include <QWebEngineView>
#include <functional>

namespace pgn::audit3d {

inline constexpr auto AuditAssetScheme = "pgn-audit";

inline void registerAuditAssetScheme() {
    QWebEngineUrlScheme scheme(AuditAssetScheme);
    scheme.setSyntax(QWebEngineUrlScheme::Syntax::Host);
    scheme.setFlags(QWebEngineUrlScheme::SecureScheme | QWebEngineUrlScheme::LocalScheme |
                    QWebEngineUrlScheme::LocalAccessAllowed | QWebEngineUrlScheme::CorsEnabled);
    QWebEngineUrlScheme::registerScheme(scheme);
}

class AuditAssetHandler final : public QWebEngineUrlSchemeHandler {
public:
    explicit AuditAssetHandler(QString prefix, QObject* parent)
        : QWebEngineUrlSchemeHandler(parent), prefix_(std::move(prefix)) {}

    void requestStarted(QWebEngineUrlRequestJob* job) override {
        const auto url = job->requestUrl();
        const auto path = url.path();
        const auto name = path.mid(1);
        if (job->requestMethod() != "GET" || url.host() != "assets" || url.hasQuery() ||
            !path.startsWith('/') || name.isEmpty() || name.contains('/') || name.contains('\\') ||
            name == "." || name == "..") {
            job->fail(QWebEngineUrlRequestJob::RequestDenied);
            return;
        }
        const auto suffix = QFileInfo(name).suffix();
        QByteArray media;
        if (suffix == "html") media = "text/html";
        else if (suffix == "js" || suffix == "mjs") media = "text/javascript";
        else if (suffix == "glb") media = "model/gltf-binary";
        else if (suffix == "json") media = "application/json";
        else {
            job->fail(QWebEngineUrlRequestJob::UrlNotFound);
            return;
        }
        auto* file = new QFile(':' + prefix_ + path, job);
        if (!file->open(QIODevice::ReadOnly)) {
            job->fail(QWebEngineUrlRequestJob::UrlNotFound);
            return;
        }
        job->reply(media, file);
    }

private:
    QString prefix_;
};

class AuditAssetRequests final : public QWebEngineUrlRequestInterceptor {
public:
    using QWebEngineUrlRequestInterceptor::QWebEngineUrlRequestInterceptor;

    void interceptRequest(QWebEngineUrlRequestInfo& request) override {
        const auto url = request.requestUrl();
        if ((url.scheme() != AuditAssetScheme || url.host() != "assets") && url.scheme() != "blob" &&
            url.scheme() != "data" && url.scheme() != "about") request.block(true);
    }
};

class AuditPage final : public QWebEnginePage {
public:
    AuditPage(QWebEngineProfile* profile, QUrl entry, QObject* parent)
        : QWebEnginePage(profile, parent), entry_(std::move(entry)) {}
    std::function<void(QJsonObject)> message;

protected:
    bool acceptNavigationRequest(const QUrl& target, NavigationType, bool main) override {
        return main && target.adjusted(QUrl::RemoveFragment) == entry_;
    }

    void javaScriptConsoleMessage(JavaScriptConsoleMessageLevel, const QString& text,
                                  int, const QString& source) override {
        constexpr auto prefix = "pgn-audit:";
        if (!message || QUrl(source).adjusted(QUrl::RemoveFragment) != entry_ ||
            !text.startsWith(prefix) || text.size() > 32768) return;
        message(QJsonDocument::fromJson(text.mid(10).toUtf8()).object());
    }

private:
    QUrl entry_;
};

class Surface final : public QWebEngineView {
public:
    explicit Surface(QWidget* parent = nullptr) : QWebEngineView(parent) {}

    ~Surface() override {
        delete page_;
        if (!resource_.isEmpty()) QResource::unregisterResource(resource_, prefix_);
    }

    std::function<void()> onReady, onPreview;
    std::function<void(QString)> onError;
    std::function<void(QJsonArray)> onWatched;
    std::function<void(QJsonObject)> onAtlas;

    void start(const QString& assets, const QString&, const QString&, const QString& entry) {
        if (page_) return;
        const QFileInfo info(assets);
        prefix_ = "/pgn-audit-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (!info.isFile() || info.isSymLink() || info.size() > 100 * 1024 * 1024 ||
            !QResource::registerResource(info.canonicalFilePath(), prefix_)) {
            fail("The 3D animation assets are unavailable");
            return;
        }
        resource_ = info.canonicalFilePath();
        const QUrl entryUrl(QStringLiteral("pgn-audit://assets/") + entry);
        auto* profile = new QWebEngineProfile(this);
        profile->installUrlSchemeHandler(AuditAssetScheme, new AuditAssetHandler(prefix_, profile));
        profile->setUrlRequestInterceptor(new AuditAssetRequests(profile));
        page_ = new AuditPage(profile, entryUrl, this);
        page_->settings()->setAttribute(QWebEngineSettings::LocalContentCanAccessRemoteUrls, false);
        page_->settings()->setAttribute(QWebEngineSettings::JavascriptCanOpenWindows, false);
        page_->settings()->setAttribute(QWebEngineSettings::WebGLEnabled, true);
        QWebEngineScript bridge;
        bridge.setName(QStringLiteral("pgn-audit-local-bridge"));
        bridge.setWorldId(QWebEngineScript::MainWorld);
        bridge.setInjectionPoint(QWebEngineScript::DocumentCreation);
        bridge.setRunsOnSubFrames(false);
        bridge.setSourceCode(QStringLiteral(R"JS(
            window.chrome = window.chrome || {};
            window.chrome.webview = {postMessage(message) {
                const text = typeof message === 'string' ? message : JSON.stringify(message);
                if (typeof text === 'string' && text.length <= 32757) console.info('pgn-audit:' + text);
            }};
            // Qt 6.4 cannot use fetch on a custom scheme. Its same-origin GET
            // via XMLHttpRequest can stream the packaged model without a local server.
            const localModel = new URL('four-audit-entities.glb', location.href).href;
            const nativeFetch = window.fetch.bind(window);
            window.fetch = (request, options) => {
                const url = new URL(request instanceof Request ? request.url : request, location.href);
                const method = options?.method ?? (request instanceof Request ? request.method : 'GET');
                if (url.href !== localModel || method !== 'GET') return nativeFetch(request, options);
                return new Promise((resolve, reject) => {
                    const input = new XMLHttpRequest();
                    input.open('GET', localModel);
                    input.responseType = 'arraybuffer';
                    input.onload = () => {
                        if (input.status !== 0 && input.status !== 200 || !input.response?.byteLength) {
                            reject(new TypeError('The local audit model could not be loaded'));
                        } else {
                            resolve(new Response(input.response, {headers:{'Content-Type':'model/gltf-binary'}}));
                        }
                    };
                    input.onerror = () => reject(new TypeError('The local audit model could not be loaded'));
                    input.send();
                });
            };
        )JS") + "\n//# sourceURL=" + entryUrl.toString());
        page_->scripts().insert(bridge);
        page_->message = [this](const QJsonObject& packet) { observe(packet); };
        connect(page_, &QWebEnginePage::loadFinished, this, [this](bool ok) {
            if (!ok) fail("The local 3D audit view could not load");
        });
        setPage(page_);
        setContextMenuPolicy(Qt::NoContextMenu);
        setUrl(entryUrl);
        armReadyCheck();
    }

    void setPrewarming(bool) {}
    void suspend() { if (page_) page_->runJavaScript("window.pgnAuditSuspend?.()"); }
    void present(const QJsonObject& value) { call("pgnAuditApply", value); }
    void preview(const QJsonObject& value) { call("pgnAuditPreview", value); }
    void project(const QJsonObject& value) { call("pgnAuditProject", value); }

private:
    void call(const QString& function, const QJsonObject& value) {
        if (!ready_) return;
        const auto json = QString::fromUtf8(QJsonDocument(value).toJson(QJsonDocument::Compact));
        page_->runJavaScript(QStringLiteral("window.%1?.(%2)").arg(function, json));
    }

    void fail(const QString& error) {
        setProperty("pgn_audit3d_error", error);
        if (onError) onError(error);
    }

    // Hidden prewarm surfaces do not paint or finish loading until their tab is
    // shown. Do not turn that expected suspension into a permanent startup error.
    void armReadyCheck() {
        QTimer::singleShot(20000, this, [this] {
            if (ready_ || !property("pgn_audit3d_error").toString().isEmpty()) return;
            if (!isVisible()) {
                armReadyCheck();
                return;
            }
            fail("The 3D renderer did not become ready");
        });
    }

    void observe(const QJsonObject& packet) {
        const auto event = packet.value("event").toString();
        if (event == "ready" && !ready_) {
            ready_ = true;
            setProperty("pgn_audit3d_error", QString{});
            setProperty("pgn_audit3d_ready", true);
            if (onReady) onReady();
        } else if (event == "presented") {
            setProperty("pgn_audit3d_frame_ready", true);
        } else if (event == "error") {
            fail(packet.value("message").toString().left(500));
        } else if (ready_ && event == "preview" && onPreview) {
            onPreview();
        } else if (ready_ && event == "atlas" && onAtlas) {
            onAtlas(packet);
        } else if (ready_ && event == "watched" && onWatched) {
            QJsonArray identifiers;
            const auto values = packet.value("requests").toArray();
            if (values.size() <= 4) for (const auto& value : values) {
                const auto identifier = value.toString();
                if (identifier.size() != 64 || QByteArray::fromHex(identifier.toLatin1()).toHex() != identifier.toLatin1()) continue;
                identifiers.append(identifier);
            }
            onWatched(identifiers);
        }
    }

    AuditPage* page_{};
    QString prefix_, resource_;
    bool ready_{};
};

} // namespace pgn::audit3d
