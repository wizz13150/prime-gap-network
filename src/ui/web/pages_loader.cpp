#include "ui/web/pages.h"
#include "ui/screenless.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <dlfcn.h>
#include <utility>

namespace pgn::web {
namespace {

const Pages* pages{};

const Pages* load()
{
    const auto executable = QFile::symLinkTarget(QStringLiteral("/proc/self/exe"));
    if (!executable.startsWith('/')) return nullptr;
    const auto path = QDir(QFileInfo(executable).absolutePath()).filePath(QStringLiteral("libpgn-pages.so"));
    // Keep the handle open through the teardown of Qt and Chromium.
    auto* handle = dlopen(QFile::encodeName(path).constData(), RTLD_NOW | RTLD_LOCAL);
    if (!handle) return nullptr;
    const auto factory = reinterpret_cast<PagesFactory>(dlsym(handle, "pgnPages"));
    if (!factory) return nullptr;
    const auto* candidate = factory(PagesVersion);
    if (candidate) candidate->initialize();
    return candidate;
}

}

void loadPages()
{
    static const auto* const loaded = load();
    pages = loaded;
}

bool pagesAvailable()
{
    return pages && !ui::screenless();
}

AuditSurface* createAuditSurface(QWidget* parent)
{
    return pagesAvailable() ? pages->auditSurface(parent) : nullptr;
}

std::unique_ptr<LensSurface> createLensSurface(QWidget* parent, LensCallbacks callbacks)
{
    return pagesAvailable() ? pages->lensSurface(parent, std::move(callbacks)) : nullptr;
}

}
