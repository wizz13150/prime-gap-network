#pragma once
// Two movements that several screens share, on top of motion.h: a light that crosses a line once, and the rows of a table
// that make room for the new ones at the top.
#include "ui/motion_paint.h"

#include <QAbstractScrollArea>
#include <QCursor>
#include <QHash>
#include <QPaintEvent>
#include <QPixmap>
#include <QScrollBar>
#include <QSet>
#include <QTableWidget>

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

// Laid over a ranking that was just filled again: each row goes from the place it had to the one it has, together, and the
// light says which rows a fact changed. The table is exact at once. Not under the pointer, nor after a scroll.
class RowMoves final : public QWidget {
public:
    static constexpr int MoveMs = 520;
    // key: which row this is, whatever its place.
    RowMoves(QTableWidget* table, std::function<QString(int)> key) : QWidget(table->viewport()), table_(table), key_(std::move(key)), move_(this)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        hide();
        table->viewport()->installEventFilter(this);
        connect(table->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] { move_.finish(); });
        move_.onDone = [this] { after_ = {}; rows_.clear(); hide(); };
    }
    void before()
    {
        move_.finish();
        was_.clear();
        if (motion::Motion::possible(table_->viewport())) for (int row = 0; row < table_->rowCount(); ++row) was_.insert(key_(row), table_->rowViewportPosition(row));
    }
    void after(const QSet<QString>& changed, const QColor& color)
    {
        auto* view = table_->viewport();
        const auto was = std::exchange(was_, {});
        if (was.isEmpty() || !motion::Motion::possible(view)) return;
        const bool still = view->rect().contains(view->mapFromGlobal(QCursor::pos()));
        bool any = false;
        for (int row = 0; row < table_->rowCount(); ++row) {
            const int y = table_->rowViewportPosition(row), tall = table_->rowHeight(row);
            if (y >= view->height()) break;
            if (y + tall <= 0) continue;
            const auto key = key_(row);
            const Row one{y, tall, was.value(key, y), was.contains(key), changed.contains(key)};
            any = any || one.lit || !still && one.from != y;
            rows_.append(one);
        }
        if (!any) { rows_.clear(); return; }
        color_ = color;
        if (!still) {
            after_ = view->grab();
            ground_ = after_.toImage().pixelColor(1, std::max(0, rows_.last().y + rows_.last().tall - 3));
        }
        setGeometry(view->rect());
        show();
        raise();
        move_.play(LightMs, QEasingCurve::Linear);
    }
    bool moving() const { return move_.moving(); }
    void hold(int ms) { move_.hold(ms); }

protected:
    bool eventFilter(QObject*, QEvent* event) override
    {
        if (event->type() == QEvent::Resize || event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseMove || event->type() == QEvent::Wheel) move_.finish();
        return false;
    }
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        const double ms = move_.at() * LightMs, u = after_.isNull() ? 1 : motion::eased(motion::standard(), ms / MoveMs), dpr = after_.devicePixelRatio();
        if (u < 1) p.fillRect(QRect(0, rows_.first().y, width(), rows_.last().y + rows_.last().tall - rows_.first().y), ground_);
        // Those that go down first, those that climb over them.
        for (const bool climbs : {false, true}) for (const auto& row : rows_) {
            if ((row.y < row.from) != climbs) continue;
            const double y = row.from + (row.y - row.from) * u;
            if (u < 1) {
                p.setOpacity(row.known ? 1 : u);
                p.drawPixmap(QRectF(0, y, width(), row.tall), after_, QRectF(0, row.y * dpr, width() * dpr, row.tall * dpr));
                p.setOpacity(1);
            }
            if (row.lit) crossLight(p, QRectF(0, y, width(), row.tall), ms, color_);
        }
    }

private:
    struct Row { int y, tall, from; bool known, lit; };
    QTableWidget* table_;
    std::function<QString(int)> key_;
    QHash<QString, int> was_;
    QList<Row> rows_;
    QPixmap after_;
    QColor color_, ground_;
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
        setToolTip("One line for each second recorded, as high as what it wrote.\nAn amber mark: Horizon noted an event at that second, told in Timeline.");
    }
    void clear() { sizes_.clear(); events_.clear(); most_ = 1; move_.finish(); update(); }
    // Horizon noticed something while the recording runs: a mark stays on the line of that second.
    void event(const QColor& color) { if (sizes_.isEmpty()) return; events_.insert(int(sizes_.size()) - 1, color); move_.play(NewMs, QEasingCurve::Linear); update(); }
    int events() const { return int(events_.size()); }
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
        if (sizes_.isEmpty()) {
            QFont words(QStringLiteral("Segoe UI"));
            words.setPixelSize(12);
            p.setFont(words);
            p.setPen(QColor("#6f9296"));
            p.drawText(rect().adjusted(14, 0, -14, 0), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("While you record, each second draws one line here."));
        }
        p.setPen(Qt::NoPen);
        for (int i = std::max(0, int(sizes_.size()) - room()); i < sizes_.size(); ++i) {
            const auto r = lineAt(i);
            if (!event->region().intersects(r.toAlignedRect())) continue;
            const bool last = i + 1 == sizes_.size();
            const double u = last ? move_.at() : 1;
            p.setBrush(motion::between(QColor("#e8fffb"), QColor("#2aa587"), u));
            const double tall = r.height() * motion::eased(motion::enter(), u / .5);
            p.drawRoundedRect(QRectF(r.left(), r.bottom() - tall, r.width(), tall), 1.5, 1.5);
            if (const auto told = events_.constFind(i); told != events_.cend()) {
                const double x = r.center().x();
                p.setBrush(*told);
                p.drawRect(QRectF(x - .75, 4, 1.5, height() - 9));
                p.drawEllipse(QPointF(x, 6), 3.2, 3.2);
            }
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
    QHash<int, QColor> events_;
    qint64 most_{1};
    motion::Motion move_;
};

// A measurement of known length: one box for each second, filled when that second was really measured.
class SecondsTrack final : public QWidget {
public:
    static constexpr int FillMs = 300;
    SecondsTrack(int seconds, QWidget* parent) : QWidget(parent), all_(seconds), move_(this, [this] { return box(done_ - 1).adjusted(-2, -2, 2, 2).toAlignedRect(); })
    {
        setObjectName("pgn-benchmark-seconds");
        setFixedHeight(9);
        setToolTip(QString("One box for each second of the measurement"));
    }
    void begin() { done_ = 0; running_ = true; move_.finish(); update(); }
    void reached(double seconds)
    {
        const int now = std::clamp(int(seconds), 0, all_);
        if (now == done_) return;
        const bool one = now == done_ + 1;
        done_ = now;
        if (one) { move_.play(FillMs); update(box(done_ - 1).united(box(done_)).adjusted(-2, -2, 2, 2).toAlignedRect()); }
        else { move_.finish(); update(); }
        if (done_ == all_) running_ = false;
    }
    // Stopped before the end: what was measured is not a result.
    void stop() { running_ = false; done_ = 0; move_.finish(); update(); }
    int done() const { return done_; }
    bool moving() const { return move_.moving(); }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QColor mint("#69efc5");
        for (int i = 0; i < all_; ++i) {
            const auto r = box(i);
            if (!event->region().intersects(r.adjusted(-1, -1, 1, 1).toAlignedRect())) continue;
            const bool now = running_ && i == done_;
            p.setPen(now ? QPen(motion::faded(mint, .6), 1) : QPen(Qt::NoPen));
            p.setBrush(now ? motion::faded(mint, .28) : QColor("#0d262c"));
            p.drawRoundedRect(r, 2, 2);
            if (i >= done_) continue;
            p.setPen(Qt::NoPen);
            p.setBrush(mint);
            p.drawRoundedRect(QRectF(r.left(), r.top(), std::max(2., r.width() * (i + 1 == done_ ? move_.at() : 1)), r.height()), 2, 2);
        }
    }

private:
    QRectF box(int i) const
    {
        const double wide = double(width()) / all_;
        return {i * wide + 1, 1.5, wide - 3, 6};
    }
    int all_, done_{};
    bool running_{};
    motion::Motion move_;
};
}  // namespace pgn::ui::screens
