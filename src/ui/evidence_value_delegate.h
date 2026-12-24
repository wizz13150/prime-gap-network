#pragma once
#include <QHeaderView>
#include <QString>
#include <QStyledItemDelegate>
#include <QTreeView>

namespace pgn::ui {
// A proof: a block, a report root, a key, a script. Written in hexadecimal, 32 digits or more.
inline bool isProofValue(const QString& value)
{
    if (value.size() < 32) return false;
    for (const auto c : value)
        if (!((c >= u'0' && c <= u'9') || (c >= u'a' && c <= u'f') || (c >= u'A' && c <= u'F'))) return false;
    return true;
}
// Never cut (Alex, 13 Dec 2026): a value goes on to the next line, and its row grows with it. A tree asks for the height
// of a row without telling the width of its column, so every row stayed one line high and the end of a proof was lost.
// The places where a long value may break are only painted: the row, its tooltip and Ctrl+C hold the exact value.
class EvidenceValueDelegate final : public QStyledItemDelegate {
public:
    EvidenceValueDelegate(QTreeView* view, int column) : QStyledItemDelegate(view), view_(view)
    {
        connect(view->header(), &QHeaderView::sectionResized, this, [this, column](int section) {
            if (section == column) emit sizeHintChanged({});
        });
    }
    QString displayText(const QVariant& value, const QLocale& locale) const override { return breakable(QStyledItemDelegate::displayText(value, locale)); }
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        auto wide = option;
        wide.features |= QStyleOptionViewItem::WrapText;
        int before = 4;  // the padding of a row, and a little more
        if (index.column() == view_->treePosition() || (index.column() == 0 && view_->treePosition() < 0))  // the names stand after the indentation
            for (auto at = index; at.isValid(); at = at.parent()) before += view_->indentation();
        wide.rect = QRect(0, 0, qMax(40, view_->columnWidth(index.column()) - before), 100000);
        return QStyledItemDelegate::sizeHint(wide, index);
    }
    // More than sixteen characters without a space may break every eight.
    static QString breakable(const QString& text)
    {
        QString shown;
        for (qsizetype at = 0; at < text.size();) {
            auto end = at;
            while (end < text.size() && !text[end].isSpace()) ++end;
            const auto run = end - at;
            for (qsizetype n = 0; n < run; ++n) {
                if (run > 16 && n && n % 8 == 0) shown += QChar(0x200B);
                shown += text[at + n];
            }
            if (end < text.size()) shown += text[end++];
            at = end;
        }
        return shown;
    }

private:
    QTreeView* view_;
};
} // namespace pgn::ui
