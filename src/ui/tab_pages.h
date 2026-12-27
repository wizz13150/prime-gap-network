#pragma once

#include <QStackedWidget>
#include <QTabWidget>

namespace pgn::ui {

// Where a tab widget keeps its pages. A page made there is in its place at once; made apart and added later, the style of
// all it holds is worked out a second time, hidden pages too.
inline QWidget* tabPages(const QTabWidget* tabs)
{
    return tabs->findChild<QStackedWidget*>(QStringLiteral("qt_tabwidget_stackedwidget"), Qt::FindDirectChildrenOnly);
}

}  // namespace pgn::ui
