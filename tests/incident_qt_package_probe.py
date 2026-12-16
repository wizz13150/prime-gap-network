"""Tiny probes for the packaged Qt platform and external RCC files. No Horizon startup."""
import hashlib
import json
import subprocess

from incident_native import build

PROBE = r"""
#include <QApplication>
#include <QCryptographicHash>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QResource>
#include <QTabWidget>
#include <cstdio>
#include <cstdlib>
#include <QDir>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

static int report(const QJsonObject &obj) {
    puts(QJsonDocument(obj).toJson(QJsonDocument::Compact).constData());
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1) {
        QCoreApplication app(argc, argv);
        const auto args = app.arguments();
        const auto rcc = QFileInfo(args.at(1));
        if (rcc.isSymLink() || !rcc.isFile() || rcc.size() > 100*1024*1024 ||
            !QResource::registerResource(rcc.canonicalFilePath(), "/pgn-audit-test")) return 21;
        QJsonObject result;
        for (const auto &alias : args.mid(2)) {
            QResource resource(":/pgn-audit-test/" + alias);
            if (!resource.isValid()) return 22;
            result.insert(alias, QString::fromLatin1(QCryptographicHash::hash(
                resource.uncompressedData(), QCryptographicHash::Sha256).toHex()));
        }
        return report(result);
    }
#ifdef Q_OS_WIN
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
#endif
    // Observe the platform loader before Qt can present a fatal system dialog.
    qInstallMessageHandler([](QtMsgType type, const QMessageLogContext&, const QString& text) {
        fprintf(stderr, "%s\n", text.toUtf8().constData());
        fflush(stderr);
        if (text.contains("platform plugin") && text.contains("offscreen")) std::_Exit(23);
        if (type == QtFatalMsg) std::_Exit(24);
    });
    QApplication app(argc, argv);
    QJsonObject result{{"platform", app.platformName()}};
#ifdef Q_OS_WIN
    const auto module = GetModuleHandleA("qoffscreen.dll");
    wchar_t location[32768];
    if (!module) return 11;
    const auto n = GetModuleFileNameW(module, location, 32768);
    if (!n || n >= 32768) return 12;
    result.insert("loaded", QFileInfo(QString::fromWCharArray(location, n)).canonicalFilePath());
#endif
    QTabWidget tabs;
    result.insert("index", tabs.addTab(new QWidget(&tabs), "Audit"));
    result.insert("visible", tabs.isVisible());
    return report(result);
}
"""


def compile_probe(folder):
    source = folder / 'qt_package_probe.cpp'
    source.write_text(PROBE, encoding='utf-8')
    return build(source, folder)


def run_probe(exe, env, *args):
    out = subprocess.check_output([exe, *args], env=env, cwd=exe.parent, timeout=20)
    return json.loads(out)


def check_resources(exe, env, assets, expected):
    for name, sources in expected.items():
        actual = run_probe(exe, env, assets / name, *sources)
        for key, raw in sources.items():
            if actual.get(key) != hashlib.sha256(raw).hexdigest():
                raise ValueError(f"{name} differs from source {key}")
