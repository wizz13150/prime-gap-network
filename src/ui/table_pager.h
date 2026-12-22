#pragma once

#include <QEvent>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QPainter>
#include <QPolygonF>
#include <QRegularExpressionValidator>
#include <QResizeEvent>
#include <QTimer>
#include <QToolButton>
#include <QWidget>
#include <algorithm>
#include <functional>

namespace pgn::ui {

// Zero-based pages shown in a given number of places, -1 standing for an ellipsis.
// The first and last pages are always shown. At least five places are required.
inline QList<int> pagerPlaces(int page, int pages, int places)
{
    QList<int> result;
    const auto add = [&result](int first, int last) { for (int n = first; n <= last; ++n) result.append(n); };
    if (pages <= places) {
        add(0, pages - 1);
    } else if (page < places - 3) {
        add(0, places - 3);
        result.append({-1, pages - 1});
    } else if (page >= pages - (places - 3)) {
        result.append({0, -1});
        add(pages - (places - 2), pages - 1);
    } else {
        const int first = page - (places - 4) / 2;
        result.append({0, -1});
        add(first, first + places - 5);
        result.append({-1, pages - 1});
    }
    return result;
}

// The pager's chevron, drawn rather than typed or loaded, so that it looks the same on every system. Tab 02's fold
// draws the same one, turned down or up (Alex, 22 Dec 2026).
inline void paintPagerChevron(QPainter& painter, QPointF centre, double degrees, const QColor& color, bool toEnd = false)
{
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.translate(centre);
    painter.rotate(degrees);
    painter.setPen(QPen(color, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    const double x = toEnd ? -3.5 : -2;
    painter.drawPolyline(QPolygonF{{x, -4.5}, {x + 4.5, 0}, {x, 4.5}});
    if (toEnd) painter.drawLine(QPointF(4, -4.5), QPointF(4, 4.5));
    painter.restore();
}

class PagerArrow final : public QToolButton
{
public:
    PagerArrow(bool forward, bool toEnd, QWidget* parent) : QToolButton(parent), forward_(forward), toEnd_(toEnd) {}

protected:
    void paintEvent(QPaintEvent* event) override
    {
        QToolButton::paintEvent(event);
        QPainter painter(this);
        const QColor color = !isEnabled() ? QColor("#2f5058") : underMouse() ? QColor("#ffffff") : QColor("#8fe6d6");
        // Symmetric across its axis: half a turn is the mirror of the forward arrow.
        paintPagerChevron(painter, QPointF(width() / 2., height() / 2.), forward_ ? 0 : 180, color, toEnd_);
    }

private:
    bool forward_, toEnd_;
};

// First, previous, page numbers, next and last. The current page is a field: click it
// and type. Places keep their position, so repeated clicks stay under the pointer.
class TablePager final : public QWidget
{
public:
    std::function<void(int)> onPage; // Zero-based.

    explicit TablePager(QWidget* parent = nullptr) : QWidget(parent)
    {
        setStyleSheet(
            "QToolButton{min-height:0;min-width:0;background:transparent;color:#a9d8d2;border:1px solid transparent;"
            "border-radius:5px;padding:0;font:12px 'Segoe UI';}"
            "QToolButton:hover{background:#0d3a40;color:#ffffff;border-color:#2f7d80;}"
            "QToolButton:pressed{background:#082d31;}"
            "QToolButton:focus{border-color:#69efc5;}"
            "QToolButton:disabled{color:#2f5058;background:transparent;border-color:transparent;}"
            "QLineEdit{min-height:0;min-width:0;background:#0b3939;color:#f1fffc;border:1px solid #4bc9b0;"
            "border-radius:5px;padding:0;font:700 12px 'Segoe UI';selection-background-color:#69efc5;selection-color:#03131a;}"
            "QLineEdit:hover{border-color:#7fffe0;}"
            "QLineEdit:focus{background:#051b22;border-color:#69efc5;}"
            "QLineEdit:disabled{background:#06171e;color:#52757d;border-color:#23424a;}"
            // A field in place of "…" (tab 02): as quiet as the dots until it is pointed at or typed in.
            "QLineEdit#pgn-work-page-jump{background:#041418;color:#f1fffc;border:1px solid #1d4b52;font:12px 'Segoe UI';}"
            "QLineEdit#pgn-work-page-jump:hover{border-color:#2f7d80;}"
            "QLineEdit#pgn-work-page-jump:focus{background:#051b22;border-color:#69efc5;}"
            "QLineEdit#pgn-work-page-jump:disabled{background:transparent;border-color:#163239;}"
            "QLabel{color:#5d8a8f;background:transparent;font:12px 'Segoe UI';}");
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        first_ = arrow(false, true, "pgn-work-page-first", "First page", [this] { go(0); });
        previous_ = arrow(false, false, "pgn-work-page-previous", "Previous page", [this] { go(page_ - 1); });
        next_ = arrow(true, false, "pgn-work-page-next", "Next page", [this] { go(page_ + 1); });
        last_ = arrow(true, true, "pgn-work-page-last", "Last page", [this] { go(pages_ - 1); });
        for (auto* step : {previous_, next_}) step->setAutoRepeat(true), step->setAutoRepeatDelay(450), step->setAutoRepeatInterval(140);
        for (int i = 0; i < MostPlaces; ++i) {
            auto* number = new QToolButton(this);
            number->setObjectName("pgn-work-page-number");
            number->hide();
            connect(number, &QToolButton::clicked, this, [this, number] { go(number->property("page").toInt()); });
            numbers_.append(number);
        }
        static const QRegularExpression digits(QStringLiteral("[0-9]{0,9}"));
        for (int i = 0; i < 2; ++i) {
            auto* gap = new QLabel(QStringLiteral("…"), this);
            gap->setAlignment(Qt::AlignCenter);
            gap->hide();
            gaps_.append(gap);
            // Typed, then Enter: only then is a page opened, never at each key.
            auto* jump = new QLineEdit(this);
            jump->setObjectName("pgn-work-page-jump");
            jump->setAccessibleName("Go to page");
            jump->setToolTip("Type a page number and press Enter");
            jump->setPlaceholderText(QStringLiteral("…"));
            jump->setAlignment(Qt::AlignCenter);
            jump->setContextMenuPolicy(Qt::NoContextMenu);
            jump->setValidator(new QRegularExpressionValidator(digits, jump));
            {
                auto palette = jump->palette();
                palette.setColor(QPalette::PlaceholderText, QColor("#5d8a8f"));
                jump->setPalette(palette);
            }
            jump->installEventFilter(this);
            jump->hide();
            connect(jump, &QLineEdit::returnPressed, this, [this, jump] {
                bool typed = false;
                const int wanted = jump->text().toInt(&typed);
                jump->clear();
                if (typed && wanted > 0) go(std::min(wanted, pages_) - 1);
            });
            jumps_.append(jump);
        }
        field_ = new QLineEdit(QStringLiteral("1"), this);
        field_->setObjectName("pgn-work-page-input");
        field_->setAccessibleName("Page number");
        field_->setAlignment(Qt::AlignCenter);
        field_->setContextMenuPolicy(Qt::NoContextMenu);
        field_->setValidator(new QRegularExpressionValidator(digits, field_));
        field_->installEventFilter(this);
        connect(field_, &QLineEdit::returnPressed, this, [this] {
            bool typed = false;
            const int wanted = field_->text().toInt(&typed);
            const int target = typed ? std::clamp(wanted, 1, pages_) - 1 : page_;
            go(target);
            showPageNumber();
            field_->selectAll();
        });
        refreshPlaces();
    }

    int page() const { return page_; }
    int pages() const { return pages_; }

    // Tab 02 (Alex, 22 Dec 2026): a thinner line, and a small field in place of each "…" to go to any page.
    void setCompact(int height)
    {
        height_ = arrow_ = height;
        updateGeometry();
        refreshPlaces();
    }
    void setGapFields(bool on)
    {
        gapFields_ = on;
        refreshPlaces();
    }

    void setPages(int page, int pages, bool available)
    {
        pages = std::max(1, pages);
        page = std::clamp(page, 0, pages - 1);
        if (page == page_ && pages == pages_ && available == available_) return;
        const bool turned = page != page_;
        page_ = page;
        pages_ = pages;
        available_ = available;
        // A background refresh never erases a number being typed.
        if (turned || !field_->hasFocus() || !field_->isModified()) showPageNumber();
        field_->setToolTip(pages_ > 1 ? QString("Page %1 of %2 · type a page number and press Enter").arg(page_ + 1).arg(pages_)
                                      : QStringLiteral("Only one page"));
        updateGeometry();
        refreshPlaces();
    }

    QSize sizeHint() const override { return {span(std::min(pages_, MostPlaces)), height_}; }
    QSize minimumSizeHint() const override { return {span(std::min(pages_, FewestPlaces)), height_}; }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QWidget::resizeEvent(event);
        refreshPlaces();
    }

    void changeEvent(QEvent* event) override
    {
        QWidget::changeEvent(event);
        if (field_ && (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange)) {
            updateGeometry();
            refreshPlaces();
        }
    }

    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (jumps_.contains(watched)) {
            auto* jump = static_cast<QLineEdit*>(watched);
            if (event->type() == QEvent::FocusOut) jump->clear();
            if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
                jump->clear();
                jump->clearFocus();
                return true;
            }
        }
        if (watched == field_) {
            if (event->type() == QEvent::FocusIn) QTimer::singleShot(0, field_, [field = field_] { field->selectAll(); });
            if (event->type() == QEvent::FocusOut) showPageNumber();
            if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
                showPageNumber();
                field_->clearFocus();
                return true;
            }
        }
        return QWidget::eventFilter(watched, event);
    }

private:
    static constexpr int Space = 3, MostPlaces = 9, FewestPlaces = 5;
    int height_ = 26, arrow_ = 26;
    bool gapFields_ = false;
    QList<QLineEdit*> jumps_;

    QToolButton *first_{}, *previous_{}, *next_{}, *last_{};
    QList<QToolButton*> numbers_;
    QList<QLabel*> gaps_;
    QLineEdit* field_{};
    int page_{}, pages_{1};
    bool available_{};

    template<typename Action>
    QToolButton* arrow(bool forward, bool toEnd, const char* name, const char* text, Action action)
    {
        auto* button = new PagerArrow(forward, toEnd, this);
        button->setObjectName(name);
        button->setToolTip(text);
        button->setAccessibleName(text);
        connect(button, &QToolButton::clicked, this, action);
        return button;
    }

    // One width for every place, wide enough for the last page number.
    int placeWidth() const
    {
        numbers_.first()->ensurePolished();
        QFont bold = numbers_.first()->font();
        bold.setBold(true);
        return std::max(30, QFontMetrics(bold).horizontalAdvance(QString::number(pages_)) + 14);
    }
    int span(int places) const { return 4 * (arrow_ + Space) + places * (placeWidth() + Space) - Space + 2 * Space; }

    void showPageNumber()
    {
        field_->setText(QString::number(page_ + 1));
        field_->setModified(false);
    }

    void go(int page)
    {
        page = std::clamp(page, 0, pages_ - 1);
        if (page != page_ && onPage) onPage(page);
    }

    void refreshPlaces()
    {
        int places = MostPlaces;
        while (places > FewestPlaces && span(std::min(pages_, places)) > width()) places -= 2;
        const auto shown = pagerPlaces(page_, pages_, places);
        const int cell = placeWidth();
        int x = std::max(0, (width() - span(int(shown.size()))) / 2);
        const auto put = [&x, this](QWidget* widget, int size) {
            widget->setGeometry(x, 0, size, height_);
            widget->show();
            x += size + Space;
        };
        put(first_, arrow_);
        put(previous_, arrow_);
        x += Space;
        qsizetype number = 0, gap = 0;
        for (const int page : shown) {
            if (page < 0) {
                if (gapFields_) jumps_[gap]->setEnabled(available_);
                put(gapFields_ ? static_cast<QWidget*>(jumps_[gap]) : gaps_[gap], cell);
                ++gap;
            } else if (page == page_) {
                put(field_, cell);
            } else {
                auto* button = numbers_[number++];
                button->setText(QString::number(page + 1));
                button->setAccessibleName(QString("Page %1").arg(page + 1));
                button->setProperty("page", page);
                button->setEnabled(available_);
                put(button, cell);
            }
        }
        while (number < numbers_.size()) numbers_[number++]->hide();
        for (qsizetype unused = 0; unused < gaps_.size(); ++unused) {
            if (unused >= gap || gapFields_) gaps_[unused]->hide();
            if (unused >= gap || !gapFields_) jumps_[unused]->hide();
        }
        x += Space;
        put(next_, arrow_);
        put(last_, arrow_);
        for (auto* button : {first_, previous_}) button->setEnabled(available_ && page_ > 0);
        for (auto* button : {next_, last_}) button->setEnabled(available_ && page_ < pages_ - 1);
        field_->setEnabled(available_);
        field_->setReadOnly(pages_ < 2);
    }
};

} // namespace pgn::ui
