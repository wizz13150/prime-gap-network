#pragma once
#include "ui/motion.h"
#include <QPushButton>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>
#include <QHelpEvent>
#include <QVariant>
#include <algorithm>
#include <functional>
#include "horizon_primary_navigation.h"

// Ordered projection of the cards, never a second hardware inventory.
inline QVariant MiningCardState(const QString& id,const QString& name,bool active) {
    return QVariantMap{{"id",id},{"name",name},{"active",active}};
}
// The PGN tab carries one small graphics card per card of this computer (Alex, 25 Dec 2026: a red dot there read like the
// alert of the Social tab). Lit while the card mines, amber while it is on its way, a quiet outline at rest.
// Its fan turns by one step at each reading of a card that mines: when the readings stop, so does the fan.
class MiningStatusButton final : public QPushButton {
public:
    MiningStatusButton(const QString& title,QWidget* parent=nullptr):QPushButton(title,parent) {
        setMouseTracking(true);
    }
    // The same source event that updates a card publishes its state projection.
    // Absence of an event is not an OFF event; no timer invents a transition.
    std::function<void()> widthNeeded;
    int neededWidth()const{return m_neededWidth;}
    static constexpr int CardWidth=24,CardStep=30,CardsApart=3; // beyond three, one card and "5 / 8"
    void present(const QVariantList& states){
        if(std::any_of(states.cbegin(),states.cend(),[](const QVariant& s){return lit(s.toMap());})&&!m_fan.moving())
            m_fan.play(FanMs,QEasingCurve::Linear);
        if(states==m_states)return;
        m_states=states;
        setProperty("miningCardStates",m_states);
        // Reserve a real layout region; labels and indicators never overpaint.
        const int reserve=m_states.isEmpty()?16:12+int(iconsWidth());
        setProperty("miningStatusReserve",reserve);
        setStyleSheet(QStringLiteral("padding-right:%1px;").arg(reserve));
        int labelWidth=0;
        for(const auto& line:text().split('\n'))labelWidth=qMax(labelWidth,fontMetrics().horizontalAdvance(line));
        // The width is shared with WALLET and SOCIAL: whoever lays out the three tabs reads it (widthNeeded).
        m_neededWidth=qMax(HorizonPrimaryTabWidth,labelWidth+reserve+22);
        if(widthNeeded)widthNeeded();else setMinimumWidth(m_neededWidth);
        QStringList labels;
        for(const auto& state:m_states){const auto s=state.toMap();labels.append(s["name"].toString()+": "+caption(s));}
        setAccessibleDescription(labels.join("; "));setToolTip(labels.join('\n'));
        updateGeometry();update();
    }
    pgn::ui::motion::Motion& motion(){return m_fan;}
protected:
    void paintEvent(QPaintEvent* event) override {
        QPushButton::paintEvent(event);
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
        // Selection belongs to the primary workspace, not the mining state.
        // Clip the shared orange edge to the existing rounded button outline.
        if(isChecked()){
            QPainterPath outline;outline.addRoundedRect(QRectF(rect()).adjusted(.5,.5,-.5,-.5),9,9);
            p.save();p.setClipPath(outline);p.fillRect(QRectF(0,0,5,height()),QColor("#ffad4a"));p.restore();
        }
        if(m_states.isEmpty())return;
        if(m_states.size()<=CardsApart){
            for(int i=0;i<m_states.size();++i)drawCard(p,card(i),m_states[i].toMap());
            return;
        }
        // Many cards: the first one that needs a look speaks for them, with how many of them mine.
        const auto state=summary();
        drawCard(p,card(0),state);
        p.setFont(countFont());p.setPen(ink(state));
        p.drawText(QRectF(card(0).right()+6,0,width(),height()),Qt::AlignLeft|Qt::AlignVCenter,count());
    }
    bool event(QEvent* event) override {
        if(event->type()==QEvent::ToolTip&&m_states.size()<=CardsApart){
            auto* help=static_cast<QHelpEvent*>(event);
            for(int i=0;i<m_states.size();++i)if(card(i).adjusted(-3,-6,3,6).contains(help->pos())){
                const auto s=m_states[i].toMap();
                QToolTip::showText(help->globalPos(),QStringLiteral("%1 · %2\n%3").arg(s["name"].toString(),caption(s),s["id"].toString()),this);return true;
            }
        }
        return QPushButton::event(event);
    }
private:
    static constexpr int FanMs=900;static constexpr qreal FanStep=120; // three blades: a step ends as it began
    static bool lit(const QVariantMap& state){return state.value("active").toBool()&&!state.contains("observation");}
    static QColor ink(const QVariantMap& state){return QColor(state.contains("observation")?"#ffad4a":lit(state)?"#69efc5":"#6d929b");}
    static QString caption(const QVariantMap& state){
        if(state.contains("observation"))return state.value("observation").toString();
        return state.value("active").toBool()?QStringLiteral("MINING"):QStringLiteral("INACTIVE");
    }
    static QFont countFont(){QFont font(QStringLiteral("Segoe UI"));font.setPixelSize(11);font.setWeight(QFont::DemiBold);return font;}
    QString count()const{return QStringLiteral("%1 / %2").arg(std::count_if(m_states.cbegin(),m_states.cend(),[](const QVariant& s){return lit(s.toMap());})).arg(m_states.size());}
    QVariantMap summary()const{
        for(const auto& s:m_states)if(s.toMap().contains("observation"))return s.toMap();
        for(const auto& s:m_states)if(lit(s.toMap()))return s.toMap();
        return m_states.first().toMap();
    }
    qreal iconsWidth()const{
        if(m_states.size()<=CardsApart)return CardStep*m_states.size();
        return CardStep+QFontMetricsF(countFont()).horizontalAdvance(count())+6;
    }
    QRectF card(int i)const{return QRectF(width()-6-iconsWidth()+CardStep*i,height()/2.-8,CardWidth,16);}
    QRect icons()const{return QRectF(width()-6-iconsWidth(),0,iconsWidth(),height()).toAlignedRect();}
    // A graphics card seen from its fan side: bracket, shroud, fan, connector.
    void drawCard(QPainter& p,const QRectF& at,const QVariantMap& state)const{
        const auto color=ink(state);const bool on=lit(state);
        p.save();p.translate(at.topLeft());
        if(on||state.contains("observation")){
            QRadialGradient glow(QPointF(13,7),17);auto near_=color;near_.setAlphaF(.26f);auto away=color;away.setAlphaF(0);
            glow.setColorAt(0,near_);glow.setColorAt(1,away);p.setPen(Qt::NoPen);p.setBrush(glow);p.drawEllipse(QPointF(13,7),17,14);
        }
        p.setPen(QPen(color,1.4,Qt::SolidLine,Qt::RoundCap));p.setBrush(Qt::NoBrush);
        p.drawLine(QPointF(1.2,.7),QPointF(1.2,15.3));                       // the bracket
        p.setBrush(QColor(on?"#0d3b3a":"#06181f"));p.drawRoundedRect(QRectF(3.6,1.4,19.7,10.6),2,2);
        p.setPen(Qt::NoPen);p.setBrush(color);
        for(const qreal x:{7.,9.4,11.8,14.2})p.drawRect(QRectF(x,13.1,1.5,2.1)); // the connector
        const QPointF hub(10.2,6.7);
        p.setPen(QPen(color,1));p.setBrush(QColor("#02131a"));p.drawEllipse(hub,4,4);
        p.save();p.translate(hub);if(on)p.rotate(FanStep*(m_fan.at()-1));
        p.setPen(QPen(color,1.3,Qt::SolidLine,Qt::RoundCap));
        for(int blade=0;blade<3;++blade){p.drawLine(QPointF(0,0),QPointF(.9,-2.6));p.rotate(120);}
        p.restore();
        p.setPen(QPen(color,1.1,Qt::SolidLine,Qt::RoundCap));                 // the shroud's vents
        for(const qreal x:{17.,19.2,21.})p.drawLine(QPointF(x,4.2),QPointF(x,9.2));
        p.restore();
    }
    int m_neededWidth=HorizonPrimaryTabWidth;
    QVariantList m_states;
    pgn::ui::motion::Motion m_fan{this,[this]{return icons();}};
};
