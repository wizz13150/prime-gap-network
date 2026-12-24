#pragma once
// A record to submit (Alex, 24 Dec 2026, choice 48B): the title says it, and a gold light crosses the closed section once.
// Nothing opens by itself, and the title stays gold while there is something to submit.
#include "ui/motion_marks.h"

#include <QPainter>
#include <QToolButton>

namespace pgn::ui {
class RecordTitle final : public QToolButton {
public:
    static constexpr int Swap = 350, All = 1800;
    static constexpr const char* Nothing = "RECORDS TO SUBMIT";

    explicit RecordTitle(QWidget* section) : QToolButton(section), light_(new Light(section, this)), motion_(this)
    {
        setText(Nothing);
        motion_.onStep = [this] {
            if (pace_.skip(motion_)) return;
            light_->update();
            if (!motion_.moving() || motion_.at() * All < Swap + 60) update();
        };
        motion_.onDone = [this] { light_->hide(); before_ = {}; };
    }
    // `news`: a record has just been verified, it was not there at the last check.
    void present(const QString& title, bool news)
    {
        if (text() == title) return;
        motion_.finish();
        if (news && motion::Motion::possible(this)) before_ = grab();
        const bool gold = title != QLatin1String(Nothing);
        if (gold != gold_) { gold_ = gold; setStyleSheet(gold ? "font-weight:600;color:#ffd700" : "font-weight:600;color:#69efc5"); }
        setText(title);
        if (before_.isNull()) return;
        light_->setGeometry(0, 0, light_->parentWidget()->width(), geometry().bottom() + geometry().top() + 1);
        light_->raise();
        light_->show();
        motion_.play(All, QEasingCurve::Linear);
    }
    motion::Motion& clock() { return motion_; }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        const qreal u = motion_.moving() ? motion_.at() * All / Swap : 1;
        if (u >= 1 || before_.isNull()) { QToolButton::paintEvent(event); return; }
        // The former title leaves upwards, the new one takes its place.
        QStyleOptionToolButton option;
        initStyleOption(&option);
        QPixmap now(size() * devicePixelRatio());
        now.setDevicePixelRatio(devicePixelRatio());
        now.fill(Qt::transparent);
        {
            QPainter p(&now);
            p.setFont(font());
            style()->drawComplexControl(QStyle::CC_ToolButton, &option, &p, this);
        }
        QPainter p(this);
        const qreal rise = height() * .4;
        if (u < .625) { p.setOpacity(1 - u * 1.6); p.drawPixmap(QPointF(0, -rise * u), before_); }
        if (u > .375) { p.setOpacity(u * 1.6 - .6); p.drawPixmap(QPointF(0, rise * (1 - u)), now); }
    }

private:
    class Light final : public QWidget {
    public:
        Light(QWidget* section, RecordTitle* title) : QWidget(section), title_(title)
        {
            setAttribute(Qt::WA_TransparentForMouseEvents);
            setAttribute(Qt::WA_NoSystemBackground);
            setStyleSheet("background:transparent;border:0;");
            hide();
        }
        void paintEvent(QPaintEvent*) override
        {
            QPainter p(this);
            motion::sweep(p, rect(), QColor("#ffd700"), title_->motion_.moving() ? title_->motion_.at() : 1);
        }
        RecordTitle* title_;
    };
    Light* light_;
    motion::Motion motion_;
    motion::Pace pace_;
    QPixmap before_;
    bool gold_{};
};
}  // namespace pgn::ui
