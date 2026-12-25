#pragma once
#include "ui/social_face_cache.h"
#include "social/social_miner_profile.h"
#include "ui/quadrigantium_rosette.h"
#include "ui/social_dark.h"
#include "ui/social_presentation.h"
#include <QPainter>
#include <QVector>
namespace pgn::ui {
// The sheet under an expanded leaderboard row, as a display list: layout()
// decides what is drawn and where, paint() only draws it, hit() reads the same
// list. Tests check the list, so what they verify is what the miner sees.
constexpr int MinerProfilePanelHeight=176;
inline QColor meritInk(quint64 hundredths,bool above40){
    // Merit colours for a dark ground: the mining view's tiers, read as light.
    if(above40)return QColor("#c9a2ff");
    if(hundredths<3000)return SocialDark::color(SocialDark::TextSoft);
    struct Stop{quint64 merit;QRgb color;};
    constexpr Stop stops[]{{3000,0xffa893ff},{3080,0xff6ea8ff},{3140,0xff4fd0dc},{3210,0xff69cf8b},
                           {3280,0xffe6bd64},{3370,0xffff9a5c},{3450,0xffff6474},{4000,0xffff9aa5}};
    const auto value=qMin<quint64>(hundredths,4000);
    for(size_t i=1;i<std::size(stops);++i){
        if(value>stops[i].merit)continue;
        const auto a=QColor::fromRgba(stops[i-1].color),b=QColor::fromRgba(stops[i].color);
        const double part=double(value-stops[i-1].merit)/double(stops[i].merit-stops[i-1].merit);
        const auto mix=[part](int x,int y){return qRound(x+(y-x)*part);};
        return QColor(mix(a.red(),b.red()),mix(a.green(),b.green()),mix(a.blue(),b.blue()));
    }
    return QColor::fromRgba(stops[std::size(stops)-1].color);
}
struct MinerProfileItem {
    enum Kind{Text,Fill,Avatar,Rosette,Button,Bar};
    Kind kind{Text};QRect rect;QString text;QColor ink;
    int pixels{13};QFont::Weight weight{QFont::Normal};bool mono{};
    int align{Qt::AlignLeft|Qt::AlignVCenter};Qt::TextElideMode elide{Qt::ElideRight};
    QString action;bool enabled{true};
    double fraction{};int rosette{};QString subject,faceSubject;
};
class MinerProfilePanel {
public:
    static QFont font(const MinerProfileItem& item){
        QFont f(item.mono?QString("Consolas"):QString("Segoe UI"));f.setPixelSize(item.pixels);f.setWeight(item.weight);return f;
    }
    static QVector<MinerProfileItem> layout(const social::MinerProfile& p,const QRect& panel,bool canLink=true){
        using namespace SocialDark;
        QVector<MinerProfileItem> out;
        const QString dash=QString::fromUtf8("—");
        const auto text=[&](QRect r,QString value,QRgb ink,int px,QFont::Weight weight=QFont::Normal,int align=Qt::AlignLeft|Qt::AlignVCenter){
            MinerProfileItem item;item.rect=r;item.text=std::move(value);item.ink=color(ink);item.pixels=px;item.weight=weight;item.align=align;out.append(item);return out.size()-1;};
        const auto button=[&](QRect r,QString label,QString action,bool enabled=true){
            MinerProfileItem item;item.kind=MinerProfileItem::Button;item.rect=r;item.text=std::move(label);item.action=std::move(action);item.enabled=enabled;
            item.ink=color(enabled?TextSoft:TextFaint);item.pixels=12;item.weight=QFont::DemiBold;item.align=Qt::AlignCenter;out.append(item);};
        const int left=panel.left()+16,top=panel.top(),width=qMax(660,panel.width()-32);
        const int w1=width*34/100,w2=width*36/100,w3=width-w1-w2;
        const int x1=left,x2=left+w1,x3=x2+w2;
        {MinerProfileItem line;line.kind=MinerProfileItem::Fill;line.ink=color(Border);
         for(const int x:{x2-10,x3-10}){line.rect=QRect(x,top+14,1,MinerProfilePanelHeight-28);out.append(line);}}
        // Column 1: who.
        {MinerProfileItem avatar;avatar.kind=MinerProfileItem::Avatar;avatar.rect=QRect(x1,top+14,44,44);avatar.subject=p.id;avatar.faceSubject=p.faceSubject;
         avatar.text=SocialAvatarInitials(p.id,p.name);avatar.ink=color(Text);avatar.pixels=15;avatar.weight=QFont::DemiBold;avatar.align=Qt::AlignCenter;
         avatar.fraction=p.rosettes[1]&&*p.rosettes[1]!="0"?1:0; // gold ring for a miner with a recorded Gold
         out.append(avatar);}
        const int nameWidth=w1-56-22;
        text(QRect(x1+56,top+13,nameWidth,22),p.name,Text,16,QFont::DemiBold);
        text(QRect(x1+56,top+37,nameWidth,18),QString("Rank #%1").arg(p.rank)+(p.own?QString::fromUtf8(" · You"):QString{}),p.own?Accent:TextMuted,12,p.own?QFont::DemiBold:QFont::Normal);
        {const int copyWidth=52;const auto i=text(QRect(x1,top+68,w1-22-copyWidth-8,20),p.id,TextMuted,12);
         out[i].mono=true;out[i].elide=Qt::ElideMiddle;
         button(QRect(x1+w1-22-copyWidth,top+67,copyWidth,22),"Copy","copy-id");}
        text(QRect(x1,top+92,w1-22,18),!p.signingKeys?QString("No public name linked"):
             QString("%1%2 signing key%3").arg(*p.signingKeys).arg(p.signingKeysComplete?QString{}:QString("+")).arg(*p.signingKeys==1?"":"s"),TextFaint,12);
        {int x=x1;const int y=top+124,h=28;
         for(const auto& spec:{QPair<QString,QString>{"@ Mention","mention"},{"Messages","messages"},{"Link name","link"}}){
             const int w=spec.second=="mention"?88:spec.second=="messages"?84:86;
             if(x+w>x1+w1-18)break;
             button(QRect(x,y,w,h),spec.first,spec.second,spec.second!="link"||(canLink&&!p.linkKeys.isEmpty()));x+=w+8;}}
        // Column 2: work on the chain.
        const int tileWidth=(w2-22-10)/2,tileHeight=50;
        const auto tile=[&](int col,int row,QString caption,QString value,QString sub,QRgb valueInk=Text){
            const QRect r(x2+col*(tileWidth+10),top+14+row*(tileHeight+8),tileWidth,tileHeight);
            MinerProfileItem back;back.kind=MinerProfileItem::Fill;back.rect=r;back.ink=color(Surface);back.fraction=6;out.append(back);
            text(QRect(r.left()+10,r.top()+5,r.width()-20,13),std::move(caption),TextMuted,10,QFont::DemiBold);
            text(QRect(r.left()+10,r.top()+18,r.width()-20,18),std::move(value),valueInk,15,QFont::DemiBold);
            if(!sub.isEmpty())text(QRect(r.left()+10,r.top()+35,r.width()-20,12),std::move(sub),TextFaint,10);
            return r;};
        tile(0,0,"VALIDATED POSITIONS",p.positions.value_or(dash),p.share?*p.share+" of loaded rows":QString{});
        {const auto r=tile(1,0,"TICKETS VALIDATED",p.validated.value_or(dash)+" / "+p.reported.value_or(dash),
                           p.validatedPercent?QString("%1 % of reported").arg(*p.validatedPercent):QString{});
         if(p.validatedPercent){MinerProfileItem bar;bar.kind=MinerProfileItem::Bar;bar.rect=QRect(r.left()+10,r.bottom()-3,r.width()-20,2);
             bar.fraction=*p.validatedPercent/100.;bar.ink=color(Accent);out.append(bar);}}
        tile(0,1,"AUDITS VALIDATED",p.audits.value_or(dash),{});
        tile(1,1,"LAST ACTIVITY",p.lastBlock?"Block "+*p.lastBlock:dash,p.blocksAgo?social::blocksAgoLabel(*p.blocksAgo):QString{});
        if(!p.periods.isEmpty()){QStringList parts;for(const auto& period:p.periods)parts<<period.first+" "+period.second;
            text(QRect(x2,top+132,w2-22,18),parts.join(QString::fromUtf8("  ·  ")),TextMuted,12);}
        // Column 3: what was found.
        text(QRect(x3,top+14,w3,14),"RECORDED DISCOVERIES",TextMuted,10,QFont::DemiBold);
        {const QString letters="QGSBR";const QRgb inks[]{Silver,Gold,Silver,Bronze,Rust};const int step=qMin(54,(w3-4)/5);
         for(int i=0;i<5;++i){
             MinerProfileItem icon;icon.kind=MinerProfileItem::Rosette;icon.rosette=i;icon.rect=QRect(x3+i*step,top+34,24,28);
             icon.text=letters.mid(i,1);out.append(icon);
             text(QRect(x3+i*step-8,top+64,40,18),p.rosettes[i].value_or(dash),p.rosettes[i]&&*p.rosettes[i]!="0"?inks[i]:TextFaint,13,QFont::DemiBold,Qt::AlignCenter);}}
        text(QRect(x3,top+98,w3,14),"LARGEST RECORDED GAP",TextMuted,10,QFont::DemiBold);
        {const auto i=text(QRect(x3,top+114,w3,24),p.largestGap.value_or(dash),Text,18,QFont::DemiBold);
         if(p.merit){const int used=QFontMetrics(font(out[i])).horizontalAdvance(out[i].text)+10;
             const auto m=text(QRect(x3+used,top+117,qMax(0,w3-used),20),"merit "+*p.merit,TextSoft,13,QFont::DemiBold);
             out[m].ink=meritInk(p.meritHundredths,p.meritAbove40);}}
        return out;
    }
    static void paint(QPainter& painter,const QVector<MinerProfileItem>& items,const QRect& panel,const QString& hoverAction={}){
        using namespace SocialDark;
        painter.save();painter.setClipRect(panel);painter.setRenderHint(QPainter::Antialiasing);
        painter.fillRect(panel,color(Deep));
        painter.setPen(color(Border));painter.drawLine(panel.bottomLeft(),panel.bottomRight());
        static const MeritTier tiers[]{MeritTier::Gold,MeritTier::Silver,MeritTier::Bronze,MeritTier::NearMiss};
        for(const auto& item:items){
            painter.setFont(font(item));
            switch(item.kind){
            case MinerProfileItem::Fill:
                painter.setPen(Qt::NoPen);painter.setBrush(item.ink);
                if(item.fraction>0)painter.drawRoundedRect(item.rect,item.fraction,item.fraction);else painter.fillRect(item.rect,item.ink);
                break;
            case MinerProfileItem::Avatar:{
                painter.setPen(item.fraction>0?QPen(color(Gold),2):Qt::NoPen);
                painter.setBrush(avatar(item.subject));
                painter.drawEllipse(item.rect.adjusted(1,1,-1,-1));
                const auto portrait=item.rect.adjusted(2,2,-2,-2);
                if(SocialDrawFace(&painter,portrait,item.faceSubject)||SocialDrawFace(&painter,portrait,item.subject))break;
                painter.setPen(item.ink);painter.drawText(item.rect,item.align,item.text);
                break;
            }
            case MinerProfileItem::Rosette:
                (item.rosette?gapRosetteIcon(tiers[item.rosette-1],false):quadrigantiumRosetteIcon()).paint(&painter,item.rect);
                break;
            case MinerProfileItem::Bar:
                painter.setPen(Qt::NoPen);painter.setBrush(color(Border));painter.drawRoundedRect(item.rect,1,1);
                painter.setBrush(item.ink);painter.drawRoundedRect(QRect(item.rect.left(),item.rect.top(),qRound(item.rect.width()*qBound(0.,item.fraction,1.)),item.rect.height()),1,1);
                break;
            case MinerProfileItem::Button:{
                const bool hover=item.enabled&&item.action==hoverAction;
                painter.setPen(QPen(color(hover?AccentDim:BorderStrong),1));painter.setBrush(color(hover?Raised:Surface));
                painter.drawRoundedRect(QRectF(item.rect).adjusted(.5,.5,-.5,-.5),6,6);
                painter.setPen(hover?color(Text):item.ink);painter.drawText(item.rect,item.align,item.text);
                break;}
            case MinerProfileItem::Text:
                painter.setPen(item.ink);
                painter.drawText(item.rect,item.align,painter.fontMetrics().elidedText(item.text,item.elide,item.rect.width()));
                break;
            }
        }
        painter.restore();
    }
    // The enabled action under a point, or nothing.
    static QString hit(const QVector<MinerProfileItem>& items,const QPoint& at){
        for(const auto& item:items)if(item.kind==MinerProfileItem::Button&&item.enabled&&item.rect.contains(at))return item.action;
        return {};
    }
};
}
