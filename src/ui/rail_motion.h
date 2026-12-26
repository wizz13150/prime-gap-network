#pragma once
// The movements of the ticket rail of tab 01 (Alex, 24 Dec 2026: 16A, 17A and 19A). The rail already paints itself thirty
// times a second while it works, from its own clock: what is drawn on it reads that clock and adds no beat. Only the
// rosette of a Gold, which leaves the rail, has its own movement and its own sheet.
#include "ui/motion_marks.h"
#include "ui/motion_material.h"

#include <QJsonObject>
#include <QPointer>
#include <QSet>
#include <QTableWidget>
#include <QVector>

namespace pgn::ui {
// 17A: each step of the ticket validates itself: its colour blends, its tick is drawn, and the cursor glides from one
// measurement to the next one.
class TicketSteps {
public:
    static constexpr int Blend = 350, Ring = 700, Glide = 340;
    struct Look { QColor color; qreal tick{}, ring{}; };

    // `scope` names the ticket: another one is a first reading.
    void begin(const QString& scope, bool moves)
    {
        moves_ = moves;
        if (scope == scope_) return;
        scope_ = scope;
        steps_.clear();
        passed_.clear();
        answers_ = 0;
        shown_ = target_ = -1;
        cursorAt_ = -1;
    }
    // `answers`: how many times the network has answered since this card is shown. An audit already passed at the first
    // answer is an old fact.
    void answered() { ++answers_; }
    void forget() { answers_ = 0; scope_.clear(); }
    Look look(int index, const QString& audit, const QColor& color, bool passed, qint64 now)
    {
        if (index >= steps_.size()) steps_.resize(index + 1);
        auto& one = steps_[index];
        if (!one.color.isValid()) one = {color, color};
        if (one.color != color) {
            one.from = blended(one, now);
            one.color = color;
            one.since = moves_ ? now : -1;
        }
        if (passed && !passed_.contains(audit)) {
            if (passed_.size() > 64) passed_.clear();
            passed_.insert(audit);
            one.passed = moves_ && answers_ > 1 ? now : -1;
        }
        const qreal age = one.passed < 0 ? 1e9 : now - one.passed;
        return {blended(one, now), passed ? motion::soft(age / Blend) : 0., passed ? motion::bump(age, 0, Ring) : 0.};
    }
    double cursor(double measured, qint64 now)
    {
        if (measured != target_) {
            const bool forward = target_ >= 0 && measured > target_;
            shown_ = forward && moves_ ? place(now) : measured;
            target_ = measured;
            cursorAt_ = now;
        }
        return place(now);
    }
    bool moving(qint64 now) const
    {
        return (cursorAt_ >= 0 && shown_ != target_ && now - cursorAt_ < Glide + 40) || std::any_of(steps_.cbegin(), steps_.cend(), [now](const auto& one) {
            return (one.since >= 0 && now - one.since < Blend + 40) || (one.passed >= 0 && now - one.passed < Ring + 40);
        });
    }

private:
    struct Step { QColor color, from; qint64 since{-1}, passed{-1}; };
    static QColor blended(const Step& one, qint64 now)
    { return one.since < 0 || now - one.since >= Blend ? one.color : motion::between(one.from, one.color, motion::soft((now - one.since) / qreal(Blend))); }
    double place(qint64 now) const
    {
        static const auto curve = motion::standard();
        return shown_ == target_ ? target_ : motion::between(shown_, target_, motion::eased(curve, (now - cursorAt_) / qreal(Glide)));
    }
    QString scope_;
    QVector<Step> steps_;
    QSet<QString> passed_;
    double shown_{-1}, target_{-1};
    qint64 cursorAt_{-1};
    int answers_{};
    bool moves_{};
};

// 19A: a report becomes a share of a block. Horizon reads one answer, "audited", for the two audits of a report: the two
// arcs around it close together.
namespace report_marks {
inline constexpr int Says = 2600, Close = 450, Grow = 900;
inline qreal grown(qreal age) { return 1 + .35 * motion::bump(age, 0, Grow); }

inline void arcs(QPainter& p, QPointF at, qreal radius, qreal closed, const QColor& waiting, const QColor& passed)
{
    p.save();
    p.setBrush(Qt::NoBrush);
    const QRectF ring(at.x() - radius, at.y() - radius, 2 * radius, 2 * radius);
    for (const int start : {100, 280}) {
        if (closed < 1) { p.setPen(QPen(motion::faded(waiting, .32), 1.4, Qt::SolidLine, Qt::RoundCap)); p.drawArc(ring, start * 16, 160 * 16); }
        if (closed > 0) { p.setPen(QPen(passed, 1.8, Qt::SolidLine, Qt::RoundCap)); p.drawArc(ring, start * 16, qRound(160 * 16 * closed)); }
        // Each arc is drawn by a point of light.
        if (closed > 0 && closed < 1) {
            const qreal turn = (start + 160 * closed) * M_PI / 180;
            motion::drawGlow(p, at + QPointF(std::cos(turn), -std::sin(turn)) * radius, 6, passed, 1);
        }
    }
    if (closed > .9 && closed < 1) motion::drawGlow(p, at, radius * 2.2, passed, (closed - .9) * 6);
    p.restore();
}
// The blocks that carry the last settled reports of this session, at the end of the thread.
inline constexpr int Kept = 4;
inline QPointF keptAt(QPointF end, int index) { return end + QPointF(0, 15 - 10 * index); }
inline void kept(QPainter& p, QPointF at, qreal opacity)
{
    if (opacity <= 0) return;
    const QPolygonF hexagon{{0, -4.6}, {4, -2.2}, {4, 2.2}, {0, 4.6}, {-4, 2.2}, {-4, -2.2}};
    p.save();
    // A small cube of gold: its three faces, the upper one in the light.
    p.setOpacity(p.opacity() * opacity);
    p.translate(at);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor("#e0b51c"));
    p.drawPolygon(QPolygonF{{0, -4.6}, {4, -2.2}, {0, .2}, {-4, -2.2}});
    p.setBrush(QColor("#7d5f0f"));
    p.drawPolygon(QPolygonF{{-4, -2.2}, {0, .2}, {0, 4.6}, {-4, 2.2}});
    p.setBrush(QColor("#4b380c"));
    p.drawPolygon(QPolygonF{{4, -2.2}, {0, .2}, {0, 4.6}, {4, 2.2}});
    p.setPen(QPen(QColor(255, 226, 92, 210), .8));
    p.setBrush(Qt::NoBrush);
    p.drawPolygon(hexagon);
    p.restore();
}
// What has just happened to this report, in words, for the time to read them.
inline void says(QPainter& p, QPointF at, const QRectF& inside, const QString& text, const QColor& color, qreal age)
{
    const qreal opacity = motion::part(age, 100, 350) * (1 - motion::part(age, Says - 400, Says));
    if (opacity <= 0) return;
    p.save();
    QFont font("Segoe UI");
    font.setPixelSize(12);
    font.setWeight(QFont::DemiBold);
    p.setFont(font);
    const qreal width = QFontMetricsF(font).horizontalAdvance(text) + 18;
    QRectF pill(at.x() - width / 2, at.y() - 9, width, 18);
    pill.moveLeft(std::clamp(pill.left(), inside.left(), std::max(inside.left(), inside.right() - width)));
    // It rises to its place as it appears.
    pill.translate(0, 5 * (1 - motion::soft(motion::part(age, 100, 380))));
    p.setOpacity(p.opacity() * opacity);
    material::shadow(p, pill, 9, 5);
    material::plate(p, pill, 9, motion::faded(color, .8), 1, color, .45);
    material::gleam(p, pill, 9, QColor("#ffffff"), motion::part(age, 260, 900), .35);
    p.setPen(color);
    p.drawText(pill, Qt::AlignCenter, text);
    p.restore();
}
}  // namespace report_marks

// 16A: a Gold found on this computer. The two primes light up, the gap is measured between them, the rosette opens fold
// by fold and settles on its line of BEST. It says "found": its audits and its block come later.
class GoldFound final : public QWidget {
public:
    static constexpr int Arrive = 180, Leave = 2700, Land = 3550, All = 4500;

    // A sheet over the first widget that holds both the rail and the tables.
    GoldFound(QWidget* over, QWidget* rail, std::function<QPointF()> lens) : QWidget(over), rail_(rail), lens_(std::move(lens)), motion_(this)
    {
        setObjectName("pgn-gold-found");
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setStyleSheet("background:transparent;border:0;");
        hide();
        motion_.onStep = [this] { if (!pace_.skip(motion_)) follow(); };
        motion_.onDone = [this] {
            hide();
            now_ = {};
            if (next_.count) { now_ = std::exchange(next_, {}); start(); }
        };
    }
    // Several at once are one gesture: the best merit is shown, and how many there were.
    void found(const QString& pair, int gap, double merit, QTableWidget* best)
    {
        if (!motion::Motion::possible(rail_)) return;
        best_ = best;
        const bool open = motion_.moving() && motion_.at() * All < Leave - 600;
        auto& group = motion_.moving() && !open ? next_ : now_;
        ++group.count;
        if (merit > group.merit) { group.merit = merit; group.gap = gap; group.pair = pair; }
        if (!motion_.moving()) start();
    }
    QString words() const
    {
        const auto merit = QString::number(now_.merit, 'f', 3);
        return now_.count > 1 ? QString("%1 Golds found · best gap %2 · merit %3").arg(now_.count).arg(now_.gap).arg(merit) : QString("Gold found · gap %1 · merit %2").arg(now_.gap).arg(merit);
    }
    motion::Motion& clock() { return motion_; }

protected:
    void paintEvent(QPaintEvent*) override
    {
        if (!motion_.moving()) return;
        const QColor gold("#ffd700");
        const qreal time = motion_.at() * All;
        const QPointF lens = lens_();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const qreal light = motion::bump(time, Arrive, 2600), measured = motion::soft(motion::part(time, Arrive + 100, Arrive + 700));
        const qreal here = 1 - motion::part(time, Leave, Leave + 250);
        if (light > 0) motion::drawGlow(p, lens, 74, gold, .45 * light);
        if (measured > 0 && here > 0) {
            p.setOpacity(here);
            // Two primes, bright as stars, and the light that measures what lies between them.
            const QPointF one = lens + QPointF(-24, 0), other = lens + QPointF(24, 0), now = one + (other - one) * measured;
            QLinearGradient beam(one, other);
            beam.setColorAt(0, QColor("#ffb52e"));
            beam.setColorAt(.5, QColor("#fff2b0"));
            beam.setColorAt(1, QColor("#ffb52e"));
            p.setPen(QPen(motion::faded(QColor("#ffb52e"), .28), 7, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(one, now);
            p.setPen(QPen(QBrush(beam), 2.2, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(one, now);
            for (const auto& [at, lit] : {std::pair{one, 1.}, {other, motion::part(measured, .82, 1)}}) {
                motion::drawGlow(p, at, 15, gold, .9 * lit);
                p.setPen(Qt::NoPen);
                p.setBrush(motion::between(QColor("#7a6414"), gold, lit));
                p.drawEllipse(at, 4 + 1.4 * light * lit, 4 + 1.4 * light * lit);
                p.setBrush(motion::faded(QColor("#fffbe6"), lit));
                p.drawEllipse(at, 1.9, 1.9);
            }
            if (measured < 1) motion::drawGlow(p, now, 12, QColor("#fff2b0"), 1);
            material::ripple(p, other, 5, 34, gold, motion::part(time, Arrive + 640, Arrive + 1200), 2);
            // While it is being measured, the length is not written.
            QFont figures("Consolas");
            figures.setPixelSize(12);
            figures.setBold(true);
            p.setFont(figures);
            const QRectF under(lens.x() - 34, lens.y() + 6, 68, 15);
            p.setOpacity(here * motion::part(measured, .8, 1));
            material::plate(p, under, 5, motion::faded(gold, .5), .9, gold, .5);
            p.setPen(gold);
            p.drawText(under, Qt::AlignCenter, QString("Δ %1").arg(now_.gap));
            p.setOpacity(1);
        }
        const qreal open = motion::part(time, 900, 1800);
        const qreal said = motion::part(time, 1400, 1700) * (1 - motion::part(time, Leave - 100, Leave + 150));
        if (said > 0) {
            p.setOpacity(said);
            p.setFont(words(lens).second);
            const auto box = words(lens).first;
            material::shadow(p, box, 11, 6);
            material::plate(p, box, 11, motion::faded(gold, .8), 1.1, gold, .7);
            material::gleam(p, box, 11, QColor("#fff3b0"), motion::part(time, 1560, 2300), .5);
            p.setPen(gold);
            p.drawText(box, Qt::AlignCenter, words());
            p.setOpacity(1);
        }
        const auto line = landing();
        if (open > 0 && time < Land) {
            const auto [at, size] = flight(time, lens, line);
            const qreal fade = line.isNull() ? here : 1;
            motion::drawGlow(p, at, size, gold, .6 * fade * open);
            material::sparks(p, at, 46, gold, motion::part(time, 1720, 2380));
            if (time > Leave) material::comet(p, [&](int k) { return flight(std::max<qreal>(Leave, time - 16 * k), lens, line).first; }, gold, size * .22, .7 * fade * motion::bump(time, Leave, Land + 60), 12);
            p.setOpacity(fade);
            motion::rosette(p, MeritTier::Gold, at, size, open);
            p.setOpacity(1);
        }
        if (time >= Land && !line.isNull()) {
            motion::sweep(p, line, gold, motion::part(time, Land, All));
            material::ripple(p, flight(Land, lens, line).first, 8, 28, gold, motion::part(time, Land, Land + 450), 2);
        }
    }

private:
    struct Group { int count{}, gap{}; double merit{}; QString pair; };
    void start()
    {
        setGeometry(parentWidget()->rect());
        raise();
        show();
        dirty_ = {};
        motion_.play(All, QEasingCurve::Linear);
    }
    std::pair<QRectF, QFont> words(QPointF lens) const
    {
        QFont font("Segoe UI");
        font.setPixelSize(14);
        font.setWeight(QFont::DemiBold);
        return {QRectF(lens.x() + 38, lens.y() - 42, QFontMetricsF(font).horizontalAdvance(words()) + 24, 22), font};
    }
    // Its line in BEST, when it is on the screen.
    QRectF landing() const
    {
        if (!best_ || !best_->isVisible()) return {};
        for (int row = 0; row < best_->rowCount(); ++row) {
            const auto* item = best_->item(row, 0);
            if (!item || item->data(Qt::UserRole).toString() != now_.pair) continue;
            const QRect line(0, best_->rowViewportPosition(row), best_->viewport()->width(), best_->rowHeight(row));
            if (!best_->viewport()->rect().contains(line)) return {};
            return QRectF(best_->viewport()->mapTo(parentWidget(), line.topLeft()), line.size());
        }
        return {};
    }
    std::pair<QPointF, qreal> flight(qreal time, QPointF lens, const QRectF& line) const
    {
        const QPointF from = lens - QPointF(0, 26);
        if (line.isNull()) return {from, 52};
        static const auto curve = motion::standard();
        const qreal go = motion::eased(curve, motion::part(time, Leave, Land));
        // The rosettes of the table are at the right end of its first column.
        const QPointF to(line.left() + best_->columnWidth(0) - 13, line.center().y());
        return {from + (to - from) * go - QPointF(0, 26 * std::sin(M_PI * go)), motion::between(52, 18, go)};
    }
    void follow()
    {
        if (!motion_.moving()) { update(dirty_); return; }
        if (size() != parentWidget()->size()) setGeometry(parentWidget()->rect());
        const qreal time = motion_.at() * All;
        const QPointF lens = lens_();
        const auto line = landing();
        QRegion next;
        if (time < Leave + 300) next += QRectF(lens.x() - 76, lens.y() - 76, 152, 152).toAlignedRect() | words(lens).first.adjusted(-8, -8, 8, 10).toAlignedRect();
        if (time >= Leave && time < Land + 60) {
            const auto [at, size] = flight(time, lens, line);
            const auto tail = flight(std::max<qreal>(Leave, time - 200), lens, line).first;
            next += (QRectF(at, tail).normalized().adjusted(-size - 2, -size - 2, size + 2, size + 2)).toAlignedRect();
        }
        if (time >= Land && !line.isNull()) next += line.toAlignedRect() | QRectF(flight(Land, lens, line).first - QPointF(31, 31), QSizeF(62, 62)).toAlignedRect();
        update(dirty_ + next);
        dirty_ = next;
    }
    QWidget* rail_;
    std::function<QPointF()> lens_;
    QPointer<QTableWidget> best_;
    motion::Motion motion_;
    motion::Pace pace_;
    Group now_, next_;
    QRegion dirty_;
};
}  // namespace pgn::ui
