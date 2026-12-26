#pragma once
// A light runs once along the edge of a primary tab when something changed behind it (Alex, 24 Dec 2026, model 10B):
// the wallet reached the node (red to green) or lost it, or messages arrived. Then the lamp or the number alone keeps the news.
// The facts are the properties the tabs already publish; nothing is read or timed here.
#include "ui/motion_paint.h"
#include "ui/render/horizon_tab_icons.h"

#include <QAbstractButton>
#include <QDynamicPropertyChangeEvent>
#include <QEvent>
#include <QIcon>
#include <QLabel>
#include <QPainter>
#include <QPixmap>
#include <QRegion>
#include <QVariant>
#include <QWidget>

namespace pgn::ui {
class PrimaryTabLight final : public QWidget {
public:
    explicit PrimaryTabLight(QAbstractButton* tab) : QWidget(tab), tab_(tab)
    {
        setObjectName(tab->objectName() + QStringLiteral("-light"));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        resize(tab->size());
        tab->installEventFilter(this);
        online_.change(tab->property("pgn_core_online"));
        count_.change(tab->property("pgn_notification_count"));
        move_.onStep = [this] { step(); };
        move_.onDone = [this] { hide(); if (dot_) dot_->clearMask(); };
        hide();
    }
    motion::Motion& motion() { return move_; }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == tab_ && event->type() == QEvent::Resize) resize(tab_->size());
        if (watched != tab_ || event->type() != QEvent::DynamicPropertyChange) return false;
        const auto name = static_cast<QDynamicPropertyChangeEvent*>(event)->propertyName();
        if (name == "pgn_core_online") {
            const auto now = tab_->property("pgn_core_online");
            const auto was = online_.change(now);
            if (was && was->isValid()) { kind_ = now.toBool() ? Kind::Joined : Kind::Lost; last_ = tab_->icon(); shine(); }
        } else if (name == "pgn_notification_count") {
            const auto now = tab_->property("pgn_notification_count");
            const auto was = count_.change(now);
            if (was && was->isValid() && now.toInt() > was->toInt()) {
                kind_ = Kind::News;
                if (dot_) dot_->clearMask(); // a second message while the dot still grows
                dot_ = was->toInt() == 0 ? tab_->findChild<QLabel*>(tab_->objectName() + QStringLiteral("-notification")) : nullptr;
                shine();
            }
        }
        return false;
    }
    void paintEvent(QPaintEvent*) override
    {
        const double ms = move_.at() * Ms;
        if (ms >= Ms) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QColor color(kind_ == Kind::Joined ? "#69efc5" : "#ff6474");
        QLinearGradient wash(0, 0, 0, height());
        wash.setColorAt(0, motion::faded(color, .17 * motion::bump(ms, 60, Ms)));
        wash.setColorAt(1, motion::faded(color, .03 * motion::bump(ms, 60, Ms)));
        p.setPen(Qt::NoPen);
        p.setBrush(wash);
        p.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 8.5, 8.5);
        motion::drawEdge(p, QRectF(rect()).adjusted(1, 1, -1, -1), 8.5, motion::eased(motion::standard(), motion::part(ms, 400, 900)),
                         motion::eased(motion::standard(), motion::part(ms, 0, 600)), motion::faded(color, .9), 2);
    }

private:
    static constexpr int Ms = 900;
    enum class Kind { Joined, Lost, News };
    void shine()
    {
        if (!motion::Motion::possible(tab_)) return;
        show();
        raise();
        if (dot_) dot_->raise();
        move_.play(Ms, QEasingCurve::Linear);
    }
    void step()
    {
        const double ms = move_.at() * Ms;
        if (kind_ != Kind::News && !last_.isNull()) {
            // The lamp of the wallet goes from one colour to the other; its own icon comes back at the end.
            if (ms >= 260) { tab_->setIcon(last_); last_ = {}; }
            else {
                const auto &from = kind_ == Kind::Joined ? NodeOffline : NodeOnline, &to = kind_ == Kind::Joined ? NodeOnline : NodeOffline;
                tab_->setIcon(tabIcon(TabIcon::Wallet, tab_->iconSize().width(), motion::between(from, to, ms / 260)));
            }
        }
        if (dot_ && ms < 220) {
            const double grown = motion::soft(ms / 220);
            const int wide = qMax(2, qRound(dot_->width() * grown)), high = qMax(2, qRound(dot_->height() * grown));
            dot_->setMask(QRegion((dot_->width() - wide) / 2, (dot_->height() - high) / 2, wide, high, QRegion::Ellipse));
        } else if (dot_) dot_->clearMask();
        update();
    }
    QAbstractButton* tab_;
    QLabel* dot_{};
    QIcon last_;
    Kind kind_{Kind::Joined};
    motion::Watched<QVariant> online_, count_;
    motion::Motion move_{this};
};
}
