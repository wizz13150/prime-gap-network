#pragma once
// Two movements that several screens share, on top of motion.h: a light that crosses a line once, and the rows of a table
// that make room for the new ones at the top.
#include "ui/motion_paint.h"

#include <QAbstractScrollArea>
#include <QCursor>
#include <QPaintEvent>
#include <QPixmap>
#include <QScrollBar>

namespace pgn::ui::screens {
// ms after the start: the light runs along the line, then goes out. Nothing after LightMs.
inline constexpr int LightMs = 1800;
inline void crossLight(QPainter& p, const QRectF& line, qreal ms, const QColor& color)
{
    const qreal u = ms / LightMs;
    if (u <= 0 || u >= 1) return;
    const auto light = motion::faded(color, .27 * (1 - motion::part(u, .35, 1)));
    p.fillRect(QRectF(line.left(), line.top(), line.width() * motion::eased(motion::enter(), u / .35), line.height()), light);
    p.fillRect(QRectF(line.left(), line.top(), 3, line.height()), motion::faded(light, 3));
}

// Laid over a table whose rows were just replaced. The table is exact at once; pictures of it go down for a moment, then
// the light says which rows are new. Under the pointer, or for a reader further down, only the light.
class RowArrival final : public QWidget {
public:
    static constexpr int SlideMs = 420;
    explicit RowArrival(QAbstractScrollArea* table) : QWidget(table->viewport()), table_(table), move_(this)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setFocusPolicy(Qt::NoFocus);
        hide();
        table->viewport()->installEventFilter(this);
        connect(table->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] { still(); });
        move_.onStep = [this] { update(slide_ && at() < SlideMs ? rect() : band_.toAlignedRect()); };
        move_.onDone = [this] { slide_ = 0; before_ = after_ = {}; hide(); };
    }
    // Before the rows change.
    void before()
    {
        move_.finish();
        auto* view = table_->viewport();
        if (motion::Motion::possible(view) && !table_->verticalScrollBar()->value() && !view->rect().contains(view->mapFromGlobal(QCursor::pos()))) before_ = view->grab();
    }
    // After: `band` is where the new rows are now, from the top of the table.
    void arrive(const QRectF& band, const QColor& color)
    {
        auto* view = table_->viewport();
        if (band.height() <= 0 || !motion::Motion::possible(view)) { before_ = {}; return; }
        band_ = band;
        color_ = color;
        if (!before_.isNull()) after_ = view->grab();
        slide_ = before_.isNull() || band.top() != 0 ? 0 : int(std::min<qreal>(band.height(), view->height()));
        setGeometry(view->rect());
        show();
        raise();
        move_.play(LightMs, QEasingCurve::Linear);
    }
    bool moving() const { return move_.moving(); }
    bool sliding() const { return moving() && slide_ && at() < SlideMs; }
    void hold(int ms) { move_.hold(ms); }

protected:
    bool eventFilter(QObject*, QEvent* event) override
    {
        switch (event->type()) {
        case QEvent::MouseMove: case QEvent::HoverEnter: case QEvent::MouseButtonPress: case QEvent::Wheel: still(); break;
        case QEvent::Resize: move_.finish(); break;
        default: break;
        }
        return false;
    }
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        if (!sliding()) return crossLight(p, band_, at(), color_);
        const qreal u = motion::eased(motion::standard(), at() / qreal(SlideMs)), down = slide_ * u;
        p.drawPixmap(QPointF(0, down), before_);
        p.setOpacity(u);
        p.drawPixmap(QPointF(0, down - slide_), after_);
        p.setOpacity(1);
        p.setClipRect(QRectF(0, down - slide_, width(), slide_));
        p.drawPixmap(QPointF(0, down - slide_), after_);
        crossLight(p, band_.translated(0, down - slide_), at(), color_);
    }

private:
    int at() const { return int(move_.at() * LightMs); }
    void still() { if (std::exchange(slide_, 0)) update(); }
    QAbstractScrollArea* table_;
    QPixmap before_, after_;
    QRectF band_;
    QColor color_;
    int slide_{};
    motion::Motion move_;
};

// A recording: one line for each sample, as high as what it wrote. When there is no room left, the oldest go out on the left.
class SampleTrack final : public QWidget {
public:
    static constexpr int NewMs = 400, Step = 9;
    explicit SampleTrack(QWidget* parent) : QWidget(parent), move_(this, [this] { return full() ? rect() : lineAt(int(sizes_.size()) - 1).adjusted(-2, -2, 2, 2).toAlignedRect(); })
    {
        setObjectName("pgn-diagnostics-track");
        setFixedHeight(36);
        setToolTip("One line for each second recorded, as high as what it wrote");
    }
    void clear() { sizes_.clear(); most_ = 1; move_.finish(); update(); }
    void add(qint64 bytes)
    {
        sizes_.append(bytes);
        if (bytes > most_ || full()) update();
        most_ = std::max(most_, bytes);
        move_.play(NewMs, QEasingCurve::Linear);
        update(lineAt(int(sizes_.size()) - 1).adjusted(-2, -2, 2, 2).toAlignedRect());
    }
    int count() const { return int(sizes_.size()); }
    bool moving() const { return move_.moving(); }
    void hold(int ms) { move_.hold(ms); }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor("#17434d"), 1));
        p.setBrush(QColor("#04161b"));
        p.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 5, 5);
        p.setPen(Qt::NoPen);
        for (int i = std::max(0, int(sizes_.size()) - room()); i < sizes_.size(); ++i) {
            const auto r = lineAt(i);
            if (!event->region().intersects(r.toAlignedRect())) continue;
            const bool last = i + 1 == sizes_.size();
            const double u = last ? move_.at() : 1;
            p.setBrush(motion::between(QColor("#e8fffb"), QColor("#2aa587"), u));
            const double tall = r.height() * motion::eased(motion::enter(), u / .5);
            p.drawRoundedRect(QRectF(r.left(), r.bottom() - tall, r.width(), tall), 1.5, 1.5);
        }
    }

private:
    int room() const { return std::max(1, (width() - 14) / Step); }
    bool full() const { return sizes_.size() > room(); }
    QRectF lineAt(int i) const
    {
        if (i < 0) return {};
        const int place = i - std::max(0, int(sizes_.size()) - room());
        const double tall = 5 + 20. * double(sizes_[i]) / double(most_);
        return {8. + place * Step, height() - 5 - tall, 5, tall};
    }
    QList<qint64> sizes_;
    qint64 most_{1};
    motion::Motion move_;
};
}  // namespace pgn::ui::screens
