#pragma once
// A new line takes its place in a table (Alex, 24 Dec 2026, choices 18A and 23A): the lines under it go down, it appears
// in the room they leave, and a light of its colour crosses it once.
//
// The table itself is filled at once, as before: its rows, its clicks and its selection are already the new ones. This is
// a sheet laid over it for half a second, made of two pictures of the table (before and after), so the table is painted
// twice in all, not once per image. Under the pointer no line moves: only the light passes.
#include "ui/motion_marks.h"

#include <QHash>
#include <QTableWidget>
#include <QVector>

namespace pgn::ui {
class RowsOpen final : public QWidget {
public:
    static constexpr int Move = 480, Show = 200, Shown = 520, Light = 350, All = 1800;
    struct Fresh { int row{}; QColor light; };
    using Key = std::function<QString(int)>;  // names a line whatever its place

    explicit RowsOpen(QTableWidget* table) : QWidget(table->viewport()), table_(table), motion_(this)
    {
        setObjectName("pgn-rows-open");
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setStyleSheet("background:transparent;border:0;");
        hide();
        motion_.onStep = [this] { step(); };
        motion_.onDone = [this] { hide(); cover(false); before_ = after_ = {}; };
    }
    // Before the table is filled with other lines.
    void before(const Key& key)
    {
        motion_.finish();
        old_.clear();
        before_ = {};
        if (!motion::Motion::possible(table_->viewport())) return;
        for (int row = 0; row < table_->rowCount(); ++row)
            if (const auto name = key(row); !name.isEmpty()) old_.insert(name, place(row));
        before_ = table_->viewport()->grab();
    }
    // After it. `fresh` are the lines that have just come; without any nothing moves.
    void after(const Key& key, QVector<Fresh> fresh)
    {
        if (before_.isNull() || fresh.isEmpty()) { before_ = {}; return; }
        fresh_ = std::move(fresh);
        lines_.clear();
        still_ = table_->viewport()->underMouse() || before_.deviceIndependentSize().toSize() != table_->viewport()->size();
        if (!still_) {
            after_ = table_->viewport()->grab();
            const auto picture = after_.toImage();
            int pushed = 0;
            for (const auto& one : fresh_) pushed += place(one.row).height();
            for (int row = 0; row < table_->rowCount(); ++row) {
                const auto now = place(row);
                const auto was = old_.constFind(key(row));
                const bool arrives = std::any_of(fresh_.cbegin(), fresh_.cend(), [row](const auto& one) { return one.row == row; });
                const auto inside = (QPointF(now.width() - 2, now.center().y()) * after_.devicePixelRatio()).toPoint();
                lines_.append({now, was == old_.cend() ? now : *was, arrives ? Arrives : Stays,
                               arrives && picture.rect().contains(inside) ? picture.pixelColor(inside) : QColor()});
                if (was != old_.cend()) old_.erase(was);
            }
            for (const auto& gone : std::as_const(old_)) lines_.append({gone.translated(0, pushed), gone, Leaves, {}});
        }
        old_.clear();
        setGeometry(table_->viewport()->rect());
        raise();
        show();
        cover(!still_);
        motion_.play(All, QEasingCurve::Linear);
    }
    bool moving() const { return motion_.moving(); }
    motion::Motion& clock() { return motion_; }

protected:
    void paintEvent(QPaintEvent*) override
    {
        if (!motion_.moving()) return;
        QPainter p(this);
        const qreal time = motion_.at() * All;
        static const auto curve = motion::standard();
        if (covers_) {
            const qreal down = motion::eased(curve, motion::part(time, 0, Move));
            const auto cut = [&p](const QPixmap& from, const QRect& part, const QRect& at) {
                const qreal r = from.devicePixelRatio();
                p.drawPixmap(QRectF(at), from, QRectF(part.x() * r, part.y() * r, part.width() * r, part.height() * r));
            };
            cut(before_, rect(), rect());
            for (const auto& line : lines_)
                if (line.kind == Arrives) {
                    p.fillRect(line.now, line.ground);
                    p.setOpacity(motion::part(time, Show, Shown));
                    cut(after_, line.now, line.now);
                    p.setOpacity(1);
                }
            for (const auto kind : {Leaves, Stays})
                for (const auto& line : lines_)
                    if (line.kind == kind)
                        cut(kind == Leaves ? before_ : after_, kind == Leaves ? line.before : line.now,
                            line.before.translated(0, qRound((line.now.top() - line.before.top()) * down)));
        }
        for (const auto& one : fresh_) motion::sweep(p, place(one.row), one.light, motion::part(time, Light, All));
    }

private:
    enum Kind { Stays, Arrives, Leaves };
    struct Line { QRect now, before; Kind kind{}; QColor ground; };
    QRect place(int row) const { return {0, table_->rowViewportPosition(row), table_->viewport()->width(), table_->rowHeight(row)}; }
    // While the pictures cover everything, the table under them is not painted again.
    void cover(bool on) { covers_ = on; setAttribute(Qt::WA_OpaquePaintEvent, on); }
    void step()
    {
        if (pace_.skip(motion_)) return;
        if (covers_ && motion_.at() * All >= Shown) { cover(false); update(); return; }
        if (!motion_.moving() || covers_) { update(); return; }
        QRegion lit;
        for (const auto& one : fresh_) lit += place(one.row);
        update(lit);
    }
    QTableWidget* table_;
    motion::Motion motion_;
    motion::Pace pace_;
    QHash<QString, QRect> old_;
    QPixmap before_, after_;
    QVector<Line> lines_;
    QVector<Fresh> fresh_;
    bool still_{}, covers_{};
};
}  // namespace pgn::ui
