#pragma once

// The page tests inspect the real browser widget returned by the module.
#ifdef PGN_WEB_AUDIT_TEST
#include "ui/web/pages.h"
#include <QWebEnginePage>
#include <QWebEngineView>

namespace pgn::audit3d {

using Surface = QWebEngineView;
inline void registerAuditAssetScheme() { web::loadPages(); }

}
#endif
