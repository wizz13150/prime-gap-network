#include "gallery/scene.h"

#ifdef Q_OS_WIN
#include "ui/audit3d/audit_native_surface.h"

#include <QFile>
#include <QSettings>
#include <QVBoxLayout>

namespace gallery {
namespace {

using pgn::audit3d::Surface;

void runReading(Scene* scene, Surface* surface, int number)
{
    if (number == 26) {
        surface->evaluate(QStringLiteral("testLengths(0)"), [](const QString&) {});
        scene->later(180, [surface] {
            surface->evaluate(QStringLiteral(R"JS(
                pgnLensChannel({channel:'reading', what:'gaps', busy:true, read:812, total:1904});
                document.querySelector('.pane:not([hidden]) .plate:has(svg[role="img"])')?.scrollIntoView({block:'start'});
            )JS"), [](const QString&) {});
        });
        scene->later(850, [surface] {
            surface->evaluate(QStringLiteral("pgnLensChannel({channel:'reading', what:'gaps', busy:false}); testLengths(1);"),
                              [](const QString&) {});
        });
        scene->finishIn(2400);
    } else {
        const auto initial = QStringLiteral("[261, 'near', '%1', '150338268368908818019', 1292]").arg(QString(64, 'a'));
        surface->evaluate(QStringLiteral("testRead([%1]); document.getElementById('start-race')?.scrollIntoView({block:'center'});").arg(initial),
                          [](const QString&) {});
        scene->later(360, [surface, initial] {
            surface->evaluate(QStringLiteral("testRead([%1, [262,'gold','%2','150438268368908818019',1328]]);")
                                  .arg(initial, QString(64, 'c')), [](const QString&) {});
        });
        scene->finishIn(2100);
    }
}

void preparePage(Scene* scene, Surface* surface, QTimer* deadline, int number, const QString& fixture)
{
    const auto route = number == 26 ? QStringLiteral("gap-lengths") : QStringLiteral("start");
    const auto script = QStringLiteral(R"JS(
        (() => {
            if (document.readyState !== 'complete' || typeof window.pgnLively !== 'function') return false;
            const rate = 1 / %1;
            if (rate !== 1) {
                const animate = Element.prototype.animate;
                Element.prototype.animate = function (...args) {
                    const animation = animate.apply(this, args);
                    animation.playbackRate = rate;
                    return animation;
                };
            }
            history.replaceState(null, '', '#%2');
            show('%2');
            %3;
            return true;
        })()
    )JS").arg(scene->speedFactor()).arg(route, fixture);

    auto* ready = new QTimer(surface);
    ready->setInterval(100);
    QObject::connect(ready, &QTimer::timeout, surface, [scene, surface, deadline, ready, script, number] {
        ready->stop();
        surface->evaluate(script, [scene, surface, deadline, guard = QPointer<QTimer>(ready), number](const QString& result) {
            if (!guard) return;
            if (!deadline->isActive()) { guard->deleteLater(); return; }
            if (result != QStringLiteral("true")) { guard->start(); return; }
            deadline->stop();
            guard->deleteLater();
            runReading(scene, surface, number);
        });
    });
    ready->start();
}

}  // namespace

Scene* numberLensScene(int number)
{
    if (number != 26 && number != 27) return nullptr;
    QFile script(QStringLiteral(":/gallery/number_lens_fixture.js"));
    if (!script.open(QIODevice::ReadOnly)) return nullptr;
    const auto fixture = QString::fromUtf8(script.readAll());

    auto* scene = new Scene;
    auto* layout = new QVBoxLayout(scene);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* surface = new Surface(scene);
    surface->setFixedSize(1000, 630);
    layout->addWidget(surface);
    auto* deadline = new QTimer(surface);
    deadline->setSingleShot(true);
    QObject::connect(deadline, &QTimer::timeout, scene, [scene] { scene->finishIn(500); });
    surface->onReady = [scene, surface, deadline, number, fixture] { preparePage(scene, surface, deadline, number, fixture); };
    surface->onError = [scene, surface, deadline](const QString&) {
        deadline->stop();
        QTimer::singleShot(0, surface, [surface] {
            if (auto* install = surface->findChild<QPushButton*>("pgn-get-webview2")) {
                install->setEnabled(false);
                install->hide();
            }
        });
        scene->finishIn(2000);
    };
    scene->play([surface, deadline] {
        const QDir program(QCoreApplication::applicationDirPath());
        const auto profile = QFileInfo(QSettings().fileName()).absoluteDir().filePath(QStringLiteral("number-lens"));
        deadline->start(23000);
        surface->start(program.filePath("assets/number-lens.rcc"), profile, program.filePath("WebView2Loader.dll"), "number-lens.html");
    }, -1);
    return scene;
}

}  // namespace gallery

#else

namespace gallery {
Scene* numberLensScene(int) { return nullptr; }
}

#endif
