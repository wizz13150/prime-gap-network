#include "ui/web/pages.h"

#include <QCoreApplication>
#include <utility>

namespace pgn::web {

void registerAuditScheme();
AuditSurface* makeAuditSurface(QWidget* parent);
std::unique_ptr<LensSurface> makeLensSurface(QWidget* parent, LensCallbacks);

namespace {

class Module final : public Pages {
public:
    void initialize() const override
    {
        QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
        registerAuditScheme();
    }

    AuditSurface* auditSurface(QWidget* parent) const override
    {
        return makeAuditSurface(parent);
    }

    std::unique_ptr<LensSurface> lensSurface(QWidget* parent, LensCallbacks callbacks) const override
    {
        return makeLensSurface(parent, std::move(callbacks));
    }
};

}
}

extern "C" Q_DECL_EXPORT const pgn::web::Pages* pgnPages(unsigned version)
{
    if (version != pgn::web::PagesVersion) return nullptr;
    static const pgn::web::Module module;
    return &module;
}
