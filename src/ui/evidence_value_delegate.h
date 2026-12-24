#pragma once
#include <QString>
#include <QStyledItemDelegate>

namespace pgn::ui {
// A proof: a block, a report root, a key, a script. Written in hexadecimal, 32 digits or more.
inline bool isProofValue(const QString& value)
{
    if (value.size() < 32) return false;
    for (const auto c : value)
        if (!((c >= u'0' && c <= u'9') || (c >= u'a' && c <= u'f') || (c >= u'A' && c <= u'F'))) return false;
    return true;
}
// The values of the evidence panel. A proof keeps one line: its first and last digits, which are the ones people compare,
// and "…" between them. The row holds it whole, for its tooltip and for Ctrl+C.
class EvidenceValueDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const override
    {
        QStyledItemDelegate::initStyleOption(option, index);
        if (!isProofValue(index.data(Qt::DisplayRole).toString())) return;
        option->textElideMode = Qt::ElideMiddle;
        option->features &= ~QStyleOptionViewItem::WrapText;
    }
};
} // namespace pgn::ui
