#pragma once
// Is a title of a table cut? The width of its words is measured in the font that draws them, against the column.
#include <QHeaderView>
#include <algorithm>
#include <QString>
#include <QStyle>
#include <QTableView>
#include <QTreeView>

inline QString cutTitles(QHeaderView* head)
{
    QString cut;
    for (int c = 0; c < head->count(); ++c) {
        const auto title = head->model()->headerData(c, head->orientation(), Qt::DisplayRole).toString();
        if (head->isSectionHidden(c) || title.isEmpty()) continue;
        head->ensurePolished();
        // What Qt leaves to the words: the section without its margins, nor the sorting arrow where it is shown.
        const int margin = 2 * head->style()->pixelMetric(QStyle::PM_HeaderMargin, nullptr, head);
        const int arrow = head->isSortIndicatorShown() && head->sortIndicatorSection() == c ? head->style()->pixelMetric(QStyle::PM_HeaderMarkSize, nullptr, head) + margin : 0;
        const int words = head->fontMetrics().horizontalAdvance(title), least = words + margin + arrow;
        if (head->sectionSize(c) < least) cut += QString("%1: %2 of %3 px; ").arg(title).arg(head->sectionSize(c)).arg(least);
    }
    return cut;
}
// Every title of every table that is on the screen now, and the tables too wide for their place.
inline QString cutTitlesOn(QWidget* page)
{
    QString cut;
    const auto say = [&](QAbstractItemView* view, QHeaderView* head) {
        if (!view->isVisible() || !head || !head->isVisible()) return;
        if (const auto titles = cutTitles(head); !titles.isEmpty()) cut += view->objectName() + " [" + titles + "] ";
        if (head->length() > view->viewport()->width()) cut += view->objectName() + QString(" %1 px in %2; ").arg(head->length()).arg(view->viewport()->width());
    };
    for (auto* table : page->findChildren<QTableView*>()) say(table, table->horizontalHeader());
    for (auto* tree : page->findChildren<QTreeView*>()) say(tree, tree->isHeaderHidden() ? nullptr : tree->header());
    return cut;
}
