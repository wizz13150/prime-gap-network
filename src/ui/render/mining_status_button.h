#pragma once
#include "ui/motion.h"
#include <QPushButton>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>
#include <QHelpEvent>
#include <QVariant>
#include <algorithm>
#include <cmath>
#include <functional>
#include "horizon_primary_navigation.h"

// Ordered projection of the cards, never a second hardware inventory.
inline QVariant MiningCardState(const QString& id,const QString& name,bool active) {
    return QVariantMap{{"id",id},{"name",name},{"active",active}};
}
// The PGN tab carries one small graphics card per card of this person, on this computer or on a linked one (Alex, 25 Dec 2026: a red dot there read like the
// alert of the Social tab), four at most, in a square. Lit while the card mines, amber while it is on its way, a quiet outline at rest.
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
    static constexpr int CardWidth=15,CardHeight=10,CardsShown=4; // one identity mines with four cards at most
    void present(const QVariantList& states){
        if(std::any_of(states.cbegin(),states.cend(),[](const QVariant& s){return lit(s.toMap());})&&!m_fan.moving())
            m_fan.play(FanMs,QEasingCurve::Linear);
        if(states==m_states)return;
        m_states=states;
        setProperty("miningCardStates",m_states);
        // Reserve a real layout region; labels and indicators never overpaint.
        const int reserve=m_states.isEmpty()?16:20+int(iconsWidth());
        setProperty("miningStatusReserve",reserve);
        setStyleSheet(QStringLiteral("padding-right:%1px;").arg(reserve));
        int labelWidth=0;
        for(const auto& line:text().split('\n'))labelWidth=qMax(labelWidth,fontMetrics().horizontalAdvance(line));
        // The width is shared with WALLET and SOCIAL: whoever lays out the three tabs reads it (widthNeeded).
        m_neededWidth=qMax(HorizonPrimaryTabWidth,labelWidth+reserve+22+(icon().isNull()?0:iconSize().width()+4));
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
        const auto cards=shown();
        for(int i=0;i<cards.size();++i)drawCard(p,card(i),cards[i].toMap());
    }
    bool event(QEvent* event) override {
        if(event->type()==QEvent::ToolTip){
            auto* help=static_cast<QHelpEvent*>(event);
            const auto cards=shown();
            for(int i=0;i<cards.size();++i)if(m_states.size()<=CardsShown&&card(i).adjusted(-2,-1.5,2,1.5).contains(help->pos())){
                const auto s=cards[i].toMap();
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
        if(state.value("late").toBool())return QStringLiteral("NO SIGNAL");
        return state.value("active").toBool()?QStringLiteral("MINING"):QStringLiteral("INACTIVE");
    }
    // Should there ever be more than four, those that mine or start come first; the tooltip names them all.
    QVariantList shown()const{
        auto cards=m_states;
        if(cards.size()>CardsShown){
            std::stable_partition(cards.begin(),cards.end(),[](const QVariant& s){return lit(s.toMap())||s.toMap().contains("observation");});
            cards=cards.mid(0,CardsShown);
        }
        return cards;
    }
    qreal iconsWidth()const{return m_states.size()>1?2*CardWidth+4:CardWidth;}
    // One in the middle, two side by side, three or four in a square.
    QRectF card(int i)const{
        const qreal left=width()-12-iconsWidth()+(i%2)*(CardWidth+4);
        const qreal top=m_states.size()>2?height()/2.-CardHeight-1.5+(i/2)*(CardHeight+3):height()/2.-CardHeight/2.;
        return QRectF(std::round(left),std::round(top),CardWidth,CardHeight);
    }
    QRect icons()const{return QRectF(width()-14-iconsWidth(),0,iconsWidth()+4,height()).toAlignedRect();}
    // A graphics card seen from its fan side: bracket, shroud, fan, vents.
    void drawCard(QPainter& p,const QRectF& at,const QVariantMap& state)const{
        const auto color=ink(state);const bool on=lit(state);
        p.save();p.translate(at.topLeft());
        p.setPen(Qt::NoPen);p.setBrush(color);p.drawRect(QRectF(0,0,1,CardHeight));
        p.setPen(QPen(color,1));p.setBrush(QColor(on?"#0f4a45":state.contains("observation")?"#3a2a12":"#06181f"));
        p.drawRoundedRect(QRectF(2.5,.5,12,8),1.5,1.5);
        const QPointF hub(6.5,4.5);
        p.setBrush(QColor("#02131a"));p.setPen(QPen(color,.8));p.drawEllipse(hub,2.7,2.7);
        p.save();p.translate(hub);if(on)p.rotate(FanStep*(m_fan.at()-1));
        p.setPen(QPen(color,.9,Qt::SolidLine,Qt::RoundCap));
        for(int blade=0;blade<3;++blade){p.drawLine(QPointF(0,0),QPointF(.5,-1.9));p.rotate(120);}
        p.restore();
        p.setPen(Qt::NoPen);p.setBrush(color);
        for(const qreal x:{10.5,12.5})p.drawRect(QRectF(x,2.5,1,4));
        p.restore();
    }
    int m_neededWidth=HorizonPrimaryTabWidth;
    QVariantList m_states;
    pgn::ui::motion::Motion m_fan{this,[this]{return icons();}};
};
