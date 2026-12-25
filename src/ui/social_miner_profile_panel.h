#pragma once
#include "ui/social_face_cache.h"
#include "social/social_miner_profile.h"
#include "ui/date_text.h"
#include "ui/motion_marks.h"
#include "ui/open_part.h"
#include "ui/quadrigantium_rosette.h"
#include "ui/social_dark.h"
#include "ui/social_presentation.h"
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QVector>
namespace pgn::ui {
// The sheet under an expanded leaderboard row, as a display list: layout()
// decides what is drawn and where, paint() only draws it, hit() reads the same
// list. Tests check the list, so what they verify is what the miner sees.
constexpr int MinerProfilePanelHeight=176,MinerCareerHeight=208;
inline bool hasCareer(const social::MinerProfile& p){return p.career&&p.career->golds>0;}
inline int minerProfilePanelHeight(const social::MinerProfile& p){return MinerProfilePanelHeight+(hasCareer(p)?MinerCareerHeight:0);}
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
    enum Kind{Text,Fill,Avatar,Rosette,Button,Bar,Row,Column};  // Row: a line one can open; Column: a bar of the graph
    Kind kind{Text};QRect rect;QString text;QColor ink;
    int pixels{13};QFont::Weight weight{QFont::Normal};bool mono{};
    int align{Qt::AlignLeft|Qt::AlignVCenter};Qt::TextElideMode elide{Qt::ElideRight};
    QString action;bool enabled{true};
    double fraction{};int rosette{};QString subject,faceSubject;
    QString tip;bool chosen{},fresh{};QRect from;           // fresh: a Gold that has just come; from: the bar before it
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
        // The highest merit is the largest gap of a miner: one figure, with where it is on the chain when that is known.
        const auto* best=hasCareer(p)&&std::isfinite(p.career->best.merit)?&p.career->best:nullptr;
        if(best){MinerProfileItem open;open.kind=MinerProfileItem::Row;open.rect=QRect(x3-6,top+94,w3+6,70);open.action="block:"+best->block;open.tip="Open this block";out.append(open);}
        text(QRect(x3,top+98,w3,14),!best?"LARGEST RECORDED GAP":p.career->chainRecord()?QString::fromUtf8("BEST GOLD · CHAIN RECORD"):QString("BEST GOLD"),TextMuted,10,QFont::DemiBold);
        {const auto i=text(QRect(x3,top+114,w3,24),best?profileNumber(best->gap):p.largestGap.value_or(dash),Text,18,QFont::DemiBold);
         if(best||p.merit){const int used=QFontMetrics(font(out[i])).horizontalAdvance(out[i].text)+10;
             const auto m=text(QRect(x3+used,top+117,qMax(0,w3-used),20),"merit "+(best?QString::number(best->merit,'f',2):*p.merit),TextSoft,13,QFont::DemiBold);
             out[m].ink=best?meritInk(quint64(std::floor(best->merit*100)),best->merit>=40):meritInk(p.meritHundredths,p.meritAbove40);}}
        if(best)text(QRect(x3,top+141,w3,18),ticketLabel(*best)+QString::fromUtf8(" · Block ")+profileNumber(best->height),TextFaint,12);
        if(hasCareer(p))layoutCareer(out,p,QRect(left,top+MinerProfilePanelHeight,width,MinerCareerHeight));
        return out;
    }
    static QString profileNumber(quint64 value){return social::profileNumber(QString::number(value));}
    static QString ticketLabel(const social::MinerCareer::Gold& gold){return gold.ticket.isEmpty()?QString("Ticket not settled yet"):"Ticket "+gold.ticket;}
    // Under the sheet: how often the miner finds a Gold, day by day, and its last ones. A bar holds one day, or the same
    // number of days each when they are too many for the place.
    static void layoutCareer(QVector<MinerProfileItem>& out,const social::MinerProfile& p,const QRect& area){
        using namespace SocialDark;const auto& c=*p.career;
        const auto text=[&](QRect r,QString value,QRgb ink,int px,QFont::Weight weight=QFont::Normal,int align=Qt::AlignLeft|Qt::AlignVCenter)->MinerProfileItem&{
            MinerProfileItem item;item.rect=r;item.text=std::move(value);item.ink=color(ink);item.pixels=px;item.weight=weight;item.align=align;out.append(item);return out.last();};
        const auto date=[](qint64 day,const char* form="d MMM"){return QLocale::c().toString(QDate::fromJulianDay(day),QString(form));};
        const auto golds=[](int n){return n==1?QString("1 Gold"):profileNumber(n)+" Golds";};
        // Four figures.
        const auto most=std::max_element(c.days.cbegin(),c.days.cend(),[](const auto& a,const auto& b){return a.second<b.second;});
        const struct{QString caption,value,note;}figures[]{
            {"GOLDS",profileNumber(c.golds),"since "+date(c.days.first().first)},
            {"GOLD PACE",QString::number(c.last100),QString("of the last %1 blocks").arg(std::min(100,c.tip))},
            {"CURRENT STREAK",QString::number(c.streak),QString::fromUtf8("in a row · longest %1").arg(c.longest)},
            {"BEST DAY",profileNumber(most->second),date(most->first)+", UTC"}};
        const int gap=10,tile=(area.width()-3*gap)/4;
        for(int i=0;i<4;++i){const QRect r(area.left()+i*(tile+gap),area.top(),tile,50);
            MinerProfileItem back;back.kind=MinerProfileItem::Fill;back.rect=r;back.ink=color(Surface);back.fraction=6;out.append(back);
            text(QRect(r.left()+10,r.top()+5,r.width()-20,13),figures[i].caption,TextMuted,10,QFont::DemiBold);
            const auto& value=text(QRect(r.left()+10,r.top()+20,r.width()-20,24),figures[i].value,i?Text:Gold,18,QFont::DemiBold);
            const int used=QFontMetrics(font(value)).horizontalAdvance(value.text)+8;
            text(QRect(r.left()+10+used,r.top()+24,qMax(0,r.width()-20-used),18),figures[i].note,TextMuted,12);}
        // The graph.
        const int top=area.top()+64,list=std::min(460,area.width()*42/100);
        const QRect graph(area.left(),top,area.width()-list-28,130);
        text(QRect(graph.left(),top,graph.width()-230,22),QString::fromUtf8("GOLDS BY DAY · UTC"),TextMuted,10,QFont::DemiBold);
        {int x=graph.right()+1;const struct{const char* label;int days,width;}spans[]{{"All time",0,66},{"30 days",30,64},{"7 days",7,58}};
         for(const auto& s:spans){x-=s.width;MinerProfileItem chip;chip.kind=MinerProfileItem::Button;chip.rect=QRect(x,top,s.width,22);chip.text=s.label;chip.action=QString("span:%1").arg(s.days);
             chip.chosen=p.careerSpan==s.days;chip.ink=color(chip.chosen?Text:TextMuted);chip.pixels=11;chip.weight=QFont::DemiBold;chip.align=Qt::AlignCenter;out.append(chip);x-=6;}}
        const qsizetype shown=p.careerSpan>0?std::min<qsizetype>(p.careerSpan,c.days.size()):c.days.size(),first=c.days.size()-shown;
        const int places=std::max(1,graph.width()/9),each=int((shown+places-1)/places),bars=int((shown+each-1)/each);
        const auto count=[&](const social::MinerCareer& from,int bar){int n=0;const auto a=c.days[c.days.size()-qsizetype(bars-bar)*each<first?first:c.days.size()-qsizetype(bars-bar)*each].first,b=c.days[c.days.size()-1-qsizetype(bars-1-bar)*each].first;
            for(const auto& d:from.days)if(d.first>=a&&d.first<=b)n+=d.second;return std::tuple{n,a,b};};
        int high=1;for(int i=0;i<bars;++i)high=std::max(high,std::get<0>(count(c,i)));
        const int base=top+112,tall=base-top-42;const double step=double(graph.width())/bars;const int wide=std::clamp(int(step)-2,3,34);
        {MinerProfileItem line;line.kind=MinerProfileItem::Fill;line.ink=color(Border);line.rect=QRect(graph.left(),base,graph.width(),1);out.append(line);}
        const auto last=c.days.last().first;
        for(int i=0;i<bars;++i){const auto [n,a,b]=count(c,i);const int middle=graph.left()+int((i+.5)*step);
            const auto bar=[&](int value){const int h=value?std::max(3,int(std::lround(double(tall)*value/high))):0;return QRect(middle-wide/2,base-h,wide,h);};
            MinerProfileItem column;column.kind=MinerProfileItem::Column;column.rect=bar(n);column.from=p.careerBefore?bar(std::get<0>(count(*p.careerBefore,i))):column.rect;
            column.ink=color(Accent,b==last?255:150);column.tip=(a==b?date(a,"dddd d MMMM"):date(a)+QString::fromUtf8(" – ")+date(b))+(b==last?", so far: ":": ")+golds(n);out.append(column);
            if(step>=30&&n)text(QRect(middle-20,column.rect.top()-16,40,14),QString::number(n),TextSoft,11,QFont::DemiBold,Qt::AlignCenter);
            const bool named=step>=46||i==0||i==bars-1;
            if(named){const bool ends=step<46;text(QRect(ends&&i==0?graph.left():ends?graph.right()-79:middle-40,base+4,80,14),b==last&&a==b?QString("Today"):date(a),TextFaint,11,QFont::Normal,ends?(i==0?Qt::AlignLeft|Qt::AlignVCenter:Qt::AlignRight|Qt::AlignVCenter):int(Qt::AlignCenter));}}
        // The last Golds.
        const int x=area.right()-list+1;const int columns[]{0,list*16/100,list*47/100,list*62/100,list*77/100,list};
        const char* titles[]{"RECENT GOLDS","","GAP","MERIT","TICKET"};
        for(int i=0;i<5;++i)if(*titles[i])text(QRect(x+columns[i],top,(i?columns[i+1]-columns[i]:columns[2])-6,22),titles[i],TextMuted,10,QFont::DemiBold);
        for(int row=0;row<c.recent.size();++row){const auto& g=c.recent[row];const QRect line(x-8,top+24+row*21,list+8,21);
            MinerProfileItem open;open.kind=MinerProfileItem::Row;open.rect=line;open.action="block:"+g.block;open.tip="Open this block";
            open.fresh=p.careerBefore&&!p.careerBefore->recent.contains(g);out.append(open);
            const QString cells[]{profileNumber(g.height),localDateText(g.time),g.gap?profileNumber(g.gap):QString::fromUtf8("—"),std::isfinite(g.merit)?QString::number(g.merit,'f',2):QString::fromUtf8("—"),g.ticket.isEmpty()?QString("not settled"):g.ticket};
            for(int i=0;i<5;++i){auto& cell=text(QRect(x+columns[i],line.top(),columns[i+1]-columns[i]-6,21),cells[i],i==1||(i==4&&g.ticket.isEmpty())?TextMuted:TextSoft,12,i==3?QFont::DemiBold:QFont::Normal);
                if(i==3&&std::isfinite(g.merit))cell.ink=meritInk(quint64(std::floor(g.merit*100)),g.merit>=40);}}
    }
    static void paint(QPainter& painter,const QVector<MinerProfileItem>& items,const QRect& panel,const QString& hoverAction={},qreal at=1){
        using namespace SocialDark;
        painter.save();painter.setClipRect(panel);painter.setRenderHint(QPainter::Antialiasing);
        openPart::paint(painter,panel);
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
                painter.setPen(QPen(color(hover||item.chosen?AccentDim:BorderStrong),1));painter.setBrush(color(hover?Raised:item.chosen?Selected:Surface));
                painter.drawRoundedRect(QRectF(item.rect).adjusted(.5,.5,-.5,-.5),6,6);
                painter.setPen(hover?color(Text):item.ink);painter.drawText(item.rect,item.align,item.text);
                break;}
            case MinerProfileItem::Row:
                if(item.action==hoverAction)painter.fillRect(item.rect,color(Hover));
                if(item.fresh&&at<1)motion::sweep(painter,item.rect,color(SocialDark::Gold),at);
                break;
            case MinerProfileItem::Column:{
                const qreal high=motion::between(item.from.height(),item.rect.height(),motion::standard().valueForProgress(motion::part(at,0,.4)));
                if(high<=0)break;
                const QRectF bar(item.rect.left(),item.rect.bottom()+1-high,item.rect.width(),high);const qreal r=std::min<qreal>(4,std::min(bar.width()/2,high));
                QPainterPath path(bar.bottomLeft());path.lineTo(bar.left(),bar.top()+r);path.quadTo(bar.topLeft(),bar.topLeft()+QPointF(r,0));
                path.lineTo(bar.right()-r,bar.top());path.quadTo(bar.topRight(),bar.topRight()+QPointF(0,r));path.lineTo(bar.bottomRight());path.closeSubpath();
                painter.fillPath(path,item.from!=item.rect&&at<1?motion::between(color(SocialDark::Gold),item.ink,at):item.ink);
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
        for(const auto& item:items)if((item.kind==MinerProfileItem::Button||item.kind==MinerProfileItem::Row)&&item.enabled&&item.rect.contains(at))return item.action;
        return {};
    }
    // What a bar or a line says under the pointer. A bar answers over its whole height: a day without a Gold too.
    static QString tip(const QVector<MinerProfileItem>& items,const QPoint& at){
        const MinerProfileItem* nearest=nullptr;
        for(const auto& item:items){if(item.tip.isEmpty())continue;
            if(item.kind!=MinerProfileItem::Column){if(item.rect.contains(at))return item.tip;continue;}
            const int away=std::abs(item.rect.center().x()-at.x()),foot=item.rect.top()+item.rect.height();
            if(at.y()<=foot&&at.y()>foot-74&&away<=item.rect.width()/2+20&&(!nearest||away<std::abs(nearest->rect.center().x()-at.x())))nearest=&item;}
        return nearest?nearest->tip:QString{};
    }
};
}
