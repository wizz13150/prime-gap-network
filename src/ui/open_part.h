// How a part that opens under a line, or lies among others, is told from what follows it (Alex, 25 Dec 2026: "the same
// colour, I do not see where it ends"). One look for the whole application: a ground one tone lighter than the page, an
// edge on the left that ties it to the line it belongs to, and a rule that closes it.
#pragma once

#include <QHeaderView>
#include <QPainter>
#include <QRect>
#include <QTreeWidget>

namespace pgn::ui::openPart {
inline constexpr QRgb Ground = 0xff0a2630, Edge = 0xff4bc9b0, Close = 0xff245e69;
inline constexpr int EdgeWidth = 3, CloseHeight = 2;

inline void paint(QPainter& p, const QRect& area)
{
    p.fillRect(area, QColor::fromRgba(Ground));
    p.fillRect(QRect(area.left(), area.top(), EdgeWidth, area.height()), QColor::fromRgba(Edge));
    p.fillRect(QRect(area.left(), area.bottom() - CloseHeight + 1, area.width(), CloseHeight), QColor::fromRgba(Close));
}

// A tree whose opened rows are such a part.
class Tree : public QTreeWidget {
public:
    explicit Tree(QWidget* parent = nullptr) : QTreeWidget(parent)
    {
        header()->setStyleSheet(QStringLiteral("QHeaderView::section{font:600 12px 'Segoe UI';}"));  // the letters of its rows
    }
protected:
    void drawRow(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        if (!index.parent().isValid()) { QTreeWidget::drawRow(p, option, index); return; }
        const QRect row(0, option.rect.top(), viewport()->width(), option.rect.height());
        p->fillRect(row, QColor::fromRgba(Ground));
        QTreeWidget::drawRow(p, option, index);
        p->fillRect(QRect(row.left(), row.top(), EdgeWidth, row.height()), QColor::fromRgba(Edge));
        if (const auto next = indexBelow(index); !next.parent().isValid())
            p->fillRect(QRect(row.left(), row.bottom() - CloseHeight + 1, row.width(), CloseHeight), QColor::fromRgba(Close));
    }
};

// A panel that opens under the line that commands it.
class Panel : public QWidget {
public:
    using QWidget::QWidget;
protected:
    void paintEvent(QPaintEvent*) override { QPainter p(this); paint(p, rect()); }
};
}
