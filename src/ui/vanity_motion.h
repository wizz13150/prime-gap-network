#pragma once
// What the Vanity page shows of a search: the chance goes from one real measure to the next, and the letters that were
// asked for light one after the other when an address is found. The search itself knows nothing of it.
#include "ui/motion_paint.h"
#include "ui/wallet_motion.h"
#include <QProgressBar>
#include <QStyleOptionProgressBar>
#include <QStylePainter>
#include <QStyledItemDelegate>
#include <QTableWidget>

namespace pgn::ui {
// The saved address with what was asked for in the accent: the network prefix
// is quiet, the chosen start and end stand out. No vanity tool surveyed does it.
class VanityAddressDelegate final : public QStyledItemDelegate {
public:
    enum Role { FixedLength = Qt::UserRole + 10, StartLength, EndLength };
    static constexpr int NextMs = 150, LetterMs = 220, RestMs = 300;
    static constexpr double RestingLight = .15;
    explicit VanityAddressDelegate(QTableWidget* table) : QStyledItemDelegate(table), table_(table), motion_(new motion::Motion(table->viewport()))
    {
        motion_->onStep = [this] { table_->viewport()->update(table_->visualRect(found_)); };
        motion_->onDone = [this] { found_ = QPersistentModelIndex(); };
    }
    // An address has just been found and saved. It is whole in the table at once; many at a time are not shown one by one.
    void light(const QString& address)
    {
        if (motion_->moving()) return;
        for (int row = 0; row < table_->rowCount(); ++row) {
            const auto* item = table_->item(row, 1);
            if (!item || item->text() != address) continue;
            letters_ = item->data(StartLength).toInt() + item->data(EndLength).toInt();
            if (!letters_ || walletAmountsHidden()) return;
            found_ = table_->model()->index(row, 1);
            motion_->play(length(), QEasingCurve::Linear);
            return;
        }
    }
    motion::Motion& movement() { return *motion_; }
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        QStyleOptionViewItem cell(option);
        initStyleOption(&cell, index);
        const QString text = cell.text;
        cell.text.clear();
        option.widget->style()->drawControl(QStyle::CE_ItemViewItem, &cell, painter, option.widget);
        const QFontMetrics metrics(cell.font);
        const QRect area = option.rect.adjusted(8, 0, -8, 0);
        painter->save();
        painter->setFont(cell.font);
        if (metrics.horizontalAdvance(text) > area.width()) {
            painter->setPen(QColor("#e8fffb"));
            painter->drawText(area, Qt::AlignVCenter | Qt::AlignLeft, metrics.elidedText(text, Qt::ElideMiddle, area.width()));
            painter->restore();
            return;
        }
        const int fixed = index.data(FixedLength).toInt(), start = index.data(StartLength).toInt(), end = index.data(EndLength).toInt();
        const bool now = motion_->moving() && found_ == index;
        const qreal ms = motion_->at() * length();
        const std::pair<QString, const char*> parts[]{{text.left(fixed), "#6f9296"}, {text.mid(fixed, start), "#69efc5"}, {text.mid(fixed + start, text.size() - fixed - start - end), "#e8fffb"}, {text.right(end), "#69efc5"}};
        int x = area.left(), lit = 0, which = 0;
        for (const auto& [part, colour] : parts) {
            const bool asked = which % 2 == 1; // the start and the end that were chosen
            if (now && asked) {
                painter->setRenderHint(QPainter::Antialiasing);
                for (int i = 0; i < part.size(); ++i) // the lights first: none lies over a letter
                    motion::drawGlow(*painter, QPointF(x + metrics.horizontalAdvance(part.left(i)) + metrics.horizontalAdvance(part[i]) / 2., area.center().y()), 14, QColor(colour), .6 * motion::bump(ms, (lit + i) * NextMs, (lit + i) * NextMs + 500));
                for (int i = 0; i < part.size(); ++i, ++lit) {
                    const int left = x + metrics.horizontalAdvance(part.left(i)), wide = metrics.horizontalAdvance(part[i]);
                    const qreal u = motion::part(ms, lit * NextMs, lit * NextMs + LetterMs), settles = motion::part(ms, length() - 260, length());
                    const QRectF box(left, area.center().y() - metrics.height() / 2. - 1, wide, metrics.height() + 2);
                    painter->setPen(Qt::NoPen);
                    painter->setBrush(motion::faded(QColor(colour), motion::between(.24, RestingLight, settles) * u));
                    painter->drawRoundedRect(box, 2.5, 2.5);
                    painter->setPen(motion::between(QColor("#6f9296"), QColor(colour), u));
                    painter->drawText(QRect(left, area.top(), area.right() - left, area.height()), Qt::AlignVCenter | Qt::AlignLeft, QString(part[i]));
                }
            } else {
                if (asked && !part.isEmpty()) { // the letters that were asked for keep their light
                    painter->setRenderHint(QPainter::Antialiasing);
                    painter->setPen(Qt::NoPen);
                    painter->setBrush(motion::faded(QColor(colour), RestingLight));
                    painter->drawRoundedRect(QRectF(x, area.center().y() - metrics.height() / 2. - 1, metrics.horizontalAdvance(part), metrics.height() + 2), 2.5, 2.5);
                }
                // The rest can be read from the start, and comes to its full light after the letters.
                painter->setPen(now && which == 2 ? motion::between(QColor("#6f9296"), QColor(colour), motion::part(ms, letters_ * NextMs + LetterMs, letters_ * NextMs + LetterMs + RestMs)) : QColor(colour));
                painter->drawText(QRect(x, area.top(), area.right() - x, area.height()), Qt::AlignVCenter | Qt::AlignLeft, part);
            }
            x += metrics.horizontalAdvance(part);
            ++which;
        }
        painter->restore();
    }

private:
    int length() const { return letters_ * NextMs + LetterMs + RestMs + 260; }
    QTableWidget* table_;
    motion::Motion* motion_;
    QPersistentModelIndex found_;
    int letters_{};
};
// The number is the last measure, exactly; only the length of the bar goes there from the one before.
class VanityChanceBar final : public QProgressBar {
public:
    VanityChanceBar() : motion_(this) {}
    void glide(int measure)
    {
        const int before = motion_.moving() ? int(std::lround(shown())) : value();
        motion_.finish();
        setValue(measure);
        if (measure <= before || walletAmountsHidden()) return; // another search begins: at once
        from_ = before;
        motion_.play(motion::Change + 60);
    }
    motion::Motion& movement() { return motion_; }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        if (!motion_.moving()) return QProgressBar::paintEvent(event);
        QStylePainter p(this);
        QStyleOptionProgressBar option;
        initStyleOption(&option);
        option.progress = int(std::lround(shown())); // its text stays the measure
        p.drawControl(QStyle::CE_ProgressBar, option);
        // The head of the bar, in the light while it goes to its new measure.
        const qreal x = width() * (shown() - minimum()) / std::max(1, maximum() - minimum());
        QLinearGradient head(x - 46, 0, x, 0);
        head.setColorAt(0, QColor(217, 255, 241, 0));
        head.setColorAt(1, motion::faded(QColor("#d9fff1"), .6 * std::sin(M_PI * std::min(1., motion_.at() * 1.0))));
        p.fillRect(QRectF(std::max(0., x - 46), 1, std::min(46., x), height() - 2), head);
    }

private:
    qreal shown() const { return motion::between(from_, value(), motion_.at()); }
    motion::Motion motion_;
    qreal from_{};
};
}
