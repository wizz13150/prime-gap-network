#pragma once
#include "ui/range_visuals.h"
#include "ui/audit_status_presentation.h"
#include "ui/position_formats.h"
#include "ui/public_profile_store.h"
#include "wallet/ticket_atlas_snapshot.h"
#include "ui/node_presence.h"
#include <QWidget>
#include <QPainter>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QPointer>
#include <QScopedValueRollback>
#include <QTimer>
#include <QHBoxLayout>
#include <QPushButton>
#include <QLabel>
#include <QCursor>
#include <QHash>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <functional>

namespace pgn::ui {
inline QString atlasSuperscript(int value){const QString digits="⁰¹²³⁴⁵⁶⁷⁸⁹";QString result;for(const auto c:QString::number(value))result+=digits[c.digitValue()];return result;}
inline QString atlasScientificLabel(const pgn::wallet::AtlasInteger& n){const auto digits=QString::fromStdString(n.str());return "≈ "+digits.left(1)+"."+digits.mid(1,3)+"e"+QString::number(digits.size()-1);}
inline constexpr qint64 AtlasBitUnit=qint64(1)<<40;
inline qint64 atlasBitCoordinate(const pgn::wallet::AtlasInteger& n){if(n<=0)return 0;const int k=boost::multiprecision::msb(n);const pgn::wallet::AtlasInteger base=pgn::wallet::AtlasInteger(1)<<k;return qint64(k)*AtlasBitUnit+((n-base)*AtlasBitUnit/base).convert_to<qint64>();}
inline pgn::wallet::AtlasInteger atlasBitInteger(qint64 coordinate){coordinate=std::max(qint64(0),coordinate);const int k=int(coordinate/AtlasBitUnit);const pgn::wallet::AtlasInteger base=pgn::wallet::AtlasInteger(1)<<k;return base+base*(coordinate%AtlasBitUnit)/AtlasBitUnit;}
inline QString ticketAtlasCoordinateLabel(const pgn::wallet::AtlasInteger& position,const pgn::wallet::AtlasInteger& span){
    const auto digits=QString::fromStdString(position.str());if(span<1000000000000LL)return digits;
    if(position>0&&(position&(position-1))==0)return "2"+atlasSuperscript(boost::multiprecision::msb(position));
    const int significant=std::clamp(int(digits.size()-QString::fromStdString(span.str()).size()+3),5,16);
    return "≈ "+digits.left(1)+"."+digits.mid(1,significant-1)+"e"+QString::number(digits.size()-1);
}
// Stage colours and titles for the embedded rail, from the same presentation as
// the ticket table. The rail carries no palette of its own.
inline QJsonArray ticketStagePalette(){
    QJsonArray palette;
    for(const auto* state:pgn::wallet::AtlasStates){const auto status=ticketStagePresentation(state);
        palette.append(QJsonObject{{"stage",state},{"color",status.color.name()},{"title",status.text}});}
    // The blue of committed audits, worn by their tickets inside the assigned lane.
    const auto reserved=ticketStagePresentation("reserved");
    palette.append(QJsonObject{{"stage","reserved"},{"color",reserved.color.name()},{"title",reserved.text}});
    palette.append(QJsonObject{{"stage","audits_committed"},{"color",auditStatusPresentation("committed").color.name()},{"title","Audits committed"}});
    return palette;
}
inline QString ticketAtlasNumberLabel(const pgn::wallet::AtlasInteger& coordinate,
        const pgn::wallet::AtlasInteger& origin,const pgn::wallet::AtlasInteger& width){
    const pgn::wallet::AtlasInteger number=(coordinate-origin)/width+1;
    return "#"+QString::fromStdString(number.str());
}
// Refactored ticket-only use of the atlas range tiles/spans. The reservation
// calendar, zones, context actions and absolute floating-point axis are absent.
class TicketAtlasView final:public QWidget {
public:
    using Reply=std::function<void(QJsonObject,QString)>;
    using Reader=std::function<void(const QString&,const QString&,int,Reply)>;
    std::function<void(const QString&,const QString&)> inspect;
    std::function<void()> onViewportChanged,dismiss;
private:
    using Int=pgn::wallet::AtlasInteger;
    Reader reader_;QJsonObject snapshot_,selectedTicket_;QString first_,last_,selected_;
    QString readFirst_,readLast_; // viewport that snapshot_ was read for
    QTimer debounce_,poll_;QLabel *status_,*domain_;QVector<QPair<QRectF,QJsonObject>> hits_;
    QPoint pressed_;Int pressedFirst_{},pressedLast_{};bool dragging_{},busy_{},pending_{},autoFocused_{},notifying_{},bitScale_{},pressedBitScale_{},embedded_{};
    bool startupWarm_{},followActive_{true};
    bool wholeHistory_{}; // "All tickets": the settled history too (Alex, 20 Dec 2026)
    std::optional<std::pair<Int,Int>> activityBounds_;
    // The tickets the table shows now: a ticket taken since the last block is here before the Core knows it.
    std::optional<std::pair<Int,Int>> tableBounds_;
    // A new ticket is drawn among this many free ones, the lowest (self_reservations.py POOL).
    static constexpr int DrawnAmong=500;
    std::optional<Int> drawEnd_;QString drawTip_;std::optional<Int> drawFrom_;bool drawBusy_{};
    // Where the last ticket that can be drawn ends: the holes are counted from the first one, in bins of a few tickets.
    void readDrawEnd(int each=8){
        if(drawBusy_||!settledFrom_||!reader_||snapshot_.isEmpty())return;
        const auto tip=snapshot_.value("bestblockhash").toString();if(tip==drawTip_&&settledFrom_==drawFrom_)return;
        const Int origin=pgn::wallet::atlasInteger(snapshot_.value("range_origin")),limit=pgn::wallet::atlasInteger(snapshot_.value("range_limit")),width=pgn::wallet::atlasInteger(snapshot_.value("ticket_width"));
        if(width<=0||*settledFrom_<origin||*settledFrom_>=limit)return;
        const Int cell=width*each,start=origin+(*settledFrom_-origin)/width*width;const int bins=std::min(Int(512),Int((limit-start)/cell)).convert_to<int>();
        if(bins<1)return;
        // Tickets taken since the last block are not free either, and the Core does not know them yet.
        int wanted=DrawnAmong;for(const auto& entry:tableStages_)if(entry.toObject().value("stage")!=QStringLiteral("audits_passed"))++wanted;
        const auto a=text(start),b=text(start+cell*bins);drawBusy_=true;const QPointer<TicketAtlasView> guard(this);
        reader_(a,b,bins,[guard,a,b,bins,each,cell,width,start,limit,wanted,tip,from=settledFrom_](QJsonObject value,QString error){
            if(!guard)return;guard->drawBusy_=false;
            if(!error.isEmpty()||!pgn::wallet::validateTicketAtlas(value,guard->snapshot_.value("genesis").toString(),a,b,bins).isEmpty())return;
            Int free=0;int at=0;
            for(const auto& bin:value.value("bins").toArray()){
                const auto stages=bin.toObject().value("stages").toObject();Int held=0;
                for(const auto* state:pgn::wallet::AtlasStates)held+=pgn::wallet::atlasInteger(stages.value(state).toObject().value("positions"));
                ++at;if((free+=std::max(Int(0),Int(each-held/width)))>=wanted)break;
            }
            if(free<wanted&&start+cell*bins+cell<=limit&&each<4096)return guard->readDrawEnd(each*8);  // a long stretch already done
            guard->drawTip_=tip;guard->drawFrom_=from;
            if(const Int end=start+cell*at;guard->drawEnd_!=end){guard->drawEnd_=end;if(guard->followActive_&&guard->autoFocused_)guard->fitActiveArea(true);}
        });
    }
    std::optional<Int> newestSeen_;bool tableWhole_{true};
    std::optional<Int> settledFrom_; // a few tickets before the first missing one (Robert, 20 Dec 2026)
    int embeddedPanSequence_{};
    // Ticket by ticket around the pointer, 512 at a time: a bin does not say which of its tickets nobody took
    // (Alex, 20 Dec 2026: "ca gere mal les trous"). One character each: its stage's index, or '.' for a hole.
    // A bounded number of pages, whatever the length of the chain.
    static constexpr int PageTickets=512,PageLimit=24;
    QMap<qint64,QJsonObject> pages_;QList<qint64> pageOrder_;QString pagesGenesis_;std::optional<qint64> pageWanted_;bool pageBusy_{};
    void readPage(){
        if(pageBusy_||!pageWanted_||!reader_||snapshot_.isEmpty())return;
        const qint64 page=*pageWanted_;pageWanted_.reset();
        const Int origin=pgn::wallet::atlasInteger(snapshot_.value("range_origin")),limit=pgn::wallet::atlasInteger(snapshot_.value("range_limit")),width=pgn::wallet::atlasInteger(snapshot_.value("ticket_width"));
        if(width<=0||page<0)return;
        const Int start=origin+Int(page)*PageTickets*width;if(start>=limit)return;
        const int tickets=std::min(Int(PageTickets),Int((limit-start)/width)).convert_to<int>();if(tickets<1)return;
        const auto first=text(start),last=text(start+width*tickets);pageBusy_=true;const QPointer<TicketAtlasView> guard(this);
        reader_(first,last,tickets,[guard,page,first,last,tickets](QJsonObject value,QString error){
            if(!guard)return;guard->pageBusy_=false;
            if(error.isEmpty())error=pgn::wallet::validateTicketAtlas(value,guard->snapshot_.value("genesis").toString(),first,last,tickets);
            if(error.isEmpty())guard->keepPage(page,value,tickets);
            guard->readPage();
        });
    }
    void keepPage(qint64 page,const QJsonObject& value,int tickets){
        const auto bins=value.value("bins").toArray();if(bins.size()!=tickets)return;
        QString stages(tickets,QChar('.'));
        for(int i=0;i<tickets;++i){const auto held=bins[i].toObject().value("stages").toObject();
            for(int s=0;s<5;++s)if(pgn::wallet::atlasInteger(held.value(pgn::wallet::AtlasStates[s]).toObject().value("positions"))>0)
                if(stages[i]!=QChar('3'))stages[i]=QChar('0'+s);}  // a settled ticket stays settled, whoever else searched it
        if(pagesGenesis_!=value.value("genesis").toString()){pages_.clear();pageOrder_.clear();pagesGenesis_=value.value("genesis").toString();}
        pages_[page]=QJsonObject{{"first",QString::number(page*PageTickets+1)},{"tip",value.value("bestblockhash")},{"stages",stages}};
        pageOrder_.removeAll(page);pageOrder_.append(page);while(pageOrder_.size()>PageLimit)pages_.remove(pageOrder_.takeFirst());
        notifyViewport();
    }
    // The stage each ticket of the current table page shows, by request. The
    // rail draws these tickets with that stage, whatever its other sources say.
    QJsonArray tableStages_;QString tableStagesGenesis_;QHash<QString,QString> tableStageOf_;QSet<QString> tableCommitted_,tableReserved_;
    QColor tint(const QString& request,size_t s)const{if(!tableStagesApply())return color(s);
        return tableCommitted_.contains(request)?auditStatusPresentation("committed").color:tableReserved_.contains(request)?ticketStagePresentation("reserved").color:color(s);}
    bool tableStagesApply()const{return !tableStages_.isEmpty()&&tableStagesGenesis_==snapshot_.value("genesis").toString();}
    static size_t stageIndex(const QString& stage){size_t s{};while(s<5&&stage!=pgn::wallet::AtlasStates[s])++s;return s;}
    QString stageOf(const QJsonObject& item)const{
        if(tableStagesApply()){const auto found=tableStageOf_.constFind(item.value("request").toString());if(found!=tableStageOf_.cend())return *found;}
        return item.value("stage").toString();
    }
    bool readable()const{return startupWarm_||isVisible()||(embedded_&&parentWidget()&&parentWidget()->isVisible());}
    static QColor color(size_t s){return ticketStagePresentation(pgn::wallet::AtlasStates[s]).color;}
    static QString stageTitle(size_t s){return ticketStagePresentation(pgn::wallet::AtlasStates[s]).text;}
    QVector<size_t> visibleStages()const{QVector<size_t> result;const auto totals=snapshot_.value("totals").toObject();const bool table=tableStagesApply();for(size_t s=0;s<5;++s)if(totals.value(pgn::wallet::AtlasStates[s]).toObject().value("tickets").toInteger()>0||(table&&std::find(tableStageOf_.cbegin(),tableStageOf_.cend(),QString(pgn::wallet::AtlasStates[s]))!=tableStageOf_.cend()))result.append(s);if(result.isEmpty())result.append(0);return result;}
    QRectF plot()const{return {14,4,qreal(std::max(1,width()-28)),qreal(std::max(50,height()-(bitScale_?232:134)))};}
    Int first()const{return first_.isEmpty()?Int(0):Int(first_.toStdString());}
    Int last()const{return last_.isEmpty()?Int(1):Int(last_.toStdString());}
    static QString text(const Int& value){return QString::fromStdString(value.str());}
    static QString axisLabel(const Int& position,const Int& span){
        // Precision follows the visible span, not the absolute magnitude.
        // A zoomed axis must not print the same rounded value at every tick.
        return ticketAtlasCoordinateLabel(position,span);
    }
    double pixel(const Int& position)const{
        const auto area=plot();const Int a=first(),span=last()-a;
        if(bitScale_)return area.left()+area.width()*double(atlasBitCoordinate(position)-atlasBitCoordinate(a))/double(atlasBitCoordinate(last())-atlasBitCoordinate(a));
        // Conversion follows subtraction and bounded fixed-point projection.
        // Absolute 95-bit coordinates never pass through a floating-point value.
        const Int fixed=(position-a)*1000000/span;
        return area.left()+area.width()*fixed.convert_to<double>()/1000000.;
    }
    Int at(qreal x)const{const auto p=plot();const int n=std::clamp(int((x-p.left())*1000000/std::max(1.,p.width())),0,1000000);if(bitScale_){const auto a=atlasBitCoordinate(first()),b=atlasBitCoordinate(last());return std::clamp(atlasBitInteger(a+(Int(b-a)*n/1000000).convert_to<qint64>()),first(),last());}return first()+(last()-first())*n/1000000;}
    // One listener call at a time. A listener that changes the view again is already reading the new view: calling it
    // back from inside itself is how the first framing filled the stack and closed Horizon (Beta 153 to 156).
    void notifyViewport(){if(!onViewportChanged||notifying_)return;const QScopedValueRollback<bool> once(notifying_,true);onViewportChanged();}
    void viewport(Int a,Int b,bool notify=true){
        if(snapshot_.isEmpty())return;
        const Int origin=pgn::wallet::atlasInteger(snapshot_.value("range_origin")),limit=pgn::wallet::atlasInteger(snapshot_.value("range_limit"));
        Int span=b-a;if(span<=0)span=1;if(span>limit-origin)span=limit-origin;
        if(a<origin)a=origin;if(a+span>limit)a=limit-span;
        first_=text(a);last_=text(a+span);setProperty("pgn_ticket_atlas_start",first_);setProperty("pgn_ticket_atlas_end",last_);update();
        const bool entire=a==origin&&a+span==limit;
        const auto bits=[](const Int& n){return n>0?int(boost::multiprecision::msb(n))+1:1;};
        const int lowerBits=bits(a),upperBits=bits(Int(a+span-1));
        bitScale_=upperBits-lowerBits>1;setProperty("pgn_ticket_atlas_bit_scale",bitScale_);if(!embedded_)setMinimumHeight(bitScale_?285:172);
        const auto bitLabel=lowerBits==upperBits?QString("%1 bits").arg(lowerBits):QString("%1–%2 bits").arg(lowerBits).arg(upperBits);
        domain_->setText(QString("%1 · %2 · %3").arg(entire?"Network domain":"Ticket area",bitLabel,bitScale_?"one band per bit":"linear scale"));
        domain_->setToolTip("Exact integer interval ["+text(a)+", "+text(a+span)+") · upper bound excluded. This is the network search domain, not detected hardware capacity.");
        if(notify)notifyViewport();
    }
    void requestSoon(){debounce_.start();}
    // The end of the newest ticket known between two places: in the table, or in a bin of the map fine enough to tell.
    std::optional<Int> newestTicketEnd(const Int& from,const Int& to)const{
        std::optional<Int> end;const auto see=[&](const Int& a,const Int& b){if(a>=from&&b<=to&&b>a&&(!end||b>*end))end=b;};
        if(tableStagesApply())for(const auto& entry:tableStages_){const auto row=entry.toObject();
            if(row.value("start").isString()&&row.value("end").isString())see(pgn::wallet::atlasInteger(row.value("start")),pgn::wallet::atlasInteger(row.value("end")));}
        for(const auto& entry:snapshot_.value("details").toArray()){const auto row=entry.toObject();
            if(row.value("start").isString()&&row.value("end").isString())see(pgn::wallet::atlasInteger(row.value("start")),pgn::wallet::atlasInteger(row.value("end")));}
        const auto bins=snapshot_.value("bins").toArray();
        for(qsizetype i=bins.size()-1;i>=0;--i){const auto bin=bins[i].toObject();const Int a=pgn::wallet::atlasInteger(bin.value("start")),b=pgn::wallet::atlasInteger(bin.value("end"));
            if(a>=to||b<=from||b-a>(to-from)/8)continue;
            const auto stages=bin.value("stages").toObject();bool held=false;
            for(const auto* state:pgn::wallet::AtlasStates)held=held||pgn::wallet::atlasInteger(stages.value(state).toObject().value("positions"))>0;
            if(held){see(std::max(a,from),std::min(b,to));break;}}
        return end;
    }
    // True when an active area was known (so the first framing is done), false when there is none yet.
    bool fitActiveArea(bool recenter,bool notify=true){
        if(snapshot_.isEmpty())return false;
        auto bounds=activityBounds_;
        if(tableBounds_&&tableStagesApply()){
            if(bounds)bounds=std::pair{std::min(tableBounds_->first,bounds->first),std::max(tableBounds_->second,bounds->second)};
            else if(snapshot_.contains("observed_end"))bounds=tableBounds_;
        }
        if(snapshot_.contains("observed_start")&&snapshot_.contains("observed_end")){
            const Int a=pgn::wallet::atlasInteger(snapshot_.value("observed_start"));
            const Int b=pgn::wallet::atlasInteger(snapshot_.value("observed_end"));
            if(b>a){
                if(bounds)bounds=std::pair{std::min(a,bounds->first),std::max(b,bounds->second)};
                else bounds=std::pair{a,b};
            }
        }
        if(!bounds)return false;
        // Robert 20 Dec 2026: the settled history before the first missing ticket stays out of the first view.
        if(!wholeHistory_&&settledFrom_&&*settledFrom_<bounds->second){
            bounds->first=std::max(bounds->first,*settledFrom_);
            // 23 Dec 2026: the search went back to 1.48e20, below everything already done: the old tickets above stay one
            // click away. The view looks up to the last ticket that can be drawn, and one draw further for those taken
            // before lower ones came back free. It ends at the newest ticket found there (Alex, 24 Dec 2026).
            const Int width=pgn::wallet::atlasInteger(snapshot_.value("ticket_width")),reach=std::max(drawEnd_.value_or(0),Int(*settledFrom_+width*DrawnAmong))+width*DrawnAmong;
            if(width>0&&bounds->second>reach){
                // Another page, a filter or a number searched hides tickets that are still there: the end already seen stays.
                auto end=newestTicketEnd(*settledFrom_,reach);
                if(!tableWhole_&&newestSeen_&&*newestSeen_>*settledFrom_&&*newestSeen_<=reach&&(!end||*newestSeen_>*end))end=newestSeen_;
                newestSeen_=end;bounds->second=end.value_or(reach);
            }
        }
        const Int origin=pgn::wallet::atlasInteger(snapshot_.value("range_origin"));
        const Int limit=pgn::wallet::atlasInteger(snapshot_.value("range_limit"));
        const Int a=std::max(bounds->first,origin),b=std::min(bounds->second,limit);
        if(b<=a)return false;
        // What is in view stays put, unless the view is far wider than the tickets it is for.
        if(!recenter&&!first_.isEmpty()&&a>=first()&&b<=last()&&last()-first()<=(b-a)*5/4)return true;
        // Clip here: viewport() keeps the width, so a margin past the first ticket would end up on the right.
        const Int margin=std::max(Int(1),Int((b-a)/100));
        viewport(std::max(origin,Int(a-margin)),std::min(limit,Int(b+margin)),notify);
        requestSoon();
        return true;
    }
    struct Scope{QString start,end;int bins;};
    // Each bin holds whole tickets, one when the view allows it, so a single missing
    // ticket shows. The viewport itself stays where the user put it.
    Scope scope()const{
        const Scope whole{first_,last_,256};
        if(first_.isEmpty()||bitScale_||snapshot_.isEmpty())return whole;
        const Int origin=pgn::wallet::atlasInteger(snapshot_.value("range_origin")),limit=pgn::wallet::atlasInteger(snapshot_.value("range_limit"));
        const Int width=pgn::wallet::atlasInteger(snapshot_.value("ticket_width"));
        if(width<=0||first()<origin)return whole;
        for(Int tickets=std::max(Int(1),Int((last()-first())/width/512));;++tickets){
            const Int cell=width*tickets,a=origin+(first()-origin)/cell*cell,n=(last()-a+cell-1)/cell;
            if(n>512)continue;
            if(a+n*cell>limit)return whole;
            return {text(a),text(a+n*cell),n.convert_to<int>()};
        }
    }
    static QString overlaps(const QJsonObject& snapshot){
        const auto count=snapshot.value("overlapping_assignments").toInteger(-1);
        if(count<=0)return {};
        return count==1?QStringLiteral(" · 1 overlapping assignment")
                       :QStringLiteral(" · %1 overlapping assignments").arg(count);
    }
    void fetch(){
        if(!reader_||!readable())return;if(busy_){pending_=true;return;}
        const QString start=first_,end=last_;const auto asked=scope();busy_=true;pending_=false;const QPointer<TicketAtlasView> guard(this);
        reader_(asked.start,asked.end,asked.bins,[guard,start,end,asked](QJsonObject value,QString error){
            if(!guard)return;guard->busy_=false;
            if(start!=guard->first_||end!=guard->last_){guard->requestSoon();return;}
            if(error.isEmpty())error=pgn::wallet::validateTicketAtlas(value,value.value("genesis").toString(),asked.start,asked.end,asked.bins);
            if(!error.isEmpty()){
                const auto& kept=guard->snapshot_;
                const auto last=kept.isEmpty()?QString{}:
                    QStringLiteral(" · showing last map at block %1").arg(kept.value("height").toInteger())+overlaps(kept);
                guard->status_->setText("Atlas unavailable"+last+" · "+NodePresence::plain(error));
                guard->setProperty("pgn_ticket_atlas_error",error);
            }
            else{
                value.insert("details",pgn::wallet::atlasDisplayDetails(value));
                guard->snapshot_=value;guard->setProperty("pgn_ticket_atlas_snapshot",value);guard->setProperty("pgn_ticket_atlas_error",QString{});
                if(start.isEmpty())guard->viewport(pgn::wallet::atlasInteger(value.value("start")),pgn::wallet::atlasInteger(value.value("end")));
                else guard->viewport(guard->first(),guard->last());
                guard->readFirst_=guard->first_;guard->readLast_=guard->last_;
                guard->status_->setText(QString("%1 tickets in view · %2 tracked%3 · %4 · wheel to zoom, drag to move").arg(value.value("visible_assignments").toInteger()).arg(value.value("tracked_assignments").toInteger()).arg(overlaps(value)).arg(value.value("details_truncated").toBool()?QString("Coverage groups: click a color to inspect its tickets"):QString("Individual tickets: click to inspect")));
                // Framed once an active area is known: before the table page arrives there is none, and the
                // whole 68-95-bit domain stayed on screen (Alex, WIZZ, 9 Dec 2026).
                if(!guard->autoFocused_){if(guard->followActive_)guard->autoFocused_=guard->fitActiveArea(true);}
                else if(guard->followActive_)guard->fitActiveArea(false);
                if(guard->readFirst_==guard->first_&&guard->readLast_==guard->last_)guard->startupWarm_=false;
                guard->readDrawEnd();
            }
            if(guard->pending_)guard->requestSoon();
        });
    }
    void selectTicket(const QJsonObject& row){
        choose(row.value("request").toString(),row.value("ticket_number").toString(),row);
    }
    // A second click on the selected ticket releases it, as in the table.
    void choose(const QString& id,const QString& number,const QJsonObject& row={}){
        if(!id.isEmpty()&&id==selected_){
            if(dismiss)dismiss();
            else setSelected({});
            return;
        }
        if(!row.isEmpty())selectedTicket_=row;
        if(inspect)inspect(id,number);
        else setSelected(id);
    }
    // Alex 20 Dec 2026: a click opens the one ticket under the pointer. No menu to choose from a group any more.
    void inspectTicket(const Int& number){
        const Int width=pgn::wallet::atlasInteger(snapshot_.value("ticket_width")),origin=pgn::wallet::atlasInteger(snapshot_.value("range_origin"));
        const Int start=origin+(number-1)*width;
        if(width<=0||number<1||start+width>pgn::wallet::atlasInteger(snapshot_.value("range_limit")))return;
        const QPointer<TicketAtlasView> guard(this);const auto viewportStart=first_,viewportEnd=last_;
        reader_(text(start),text(start+width),1,[guard,viewportStart,viewportEnd,number=text(number)](QJsonObject value,QString error){
            if(!guard||guard->first_!=viewportStart||guard->last_!=viewportEnd)return;
            if(!error.isEmpty()){guard->status_->setText(error);return;}
            for(const auto& item:pgn::wallet::atlasDisplayDetails(value)){const auto row=item.toObject();
                if(row.value("ticket_number").toString()==number&&!row.value("request").toString().isEmpty()){guard->selectTicket(row);return;}}
            guard->status_->setText("Ticket "+number+" is not assigned yet");
        });
    }
    void zoom(int steps,qreal x){
        if(snapshot_.isEmpty()||!steps)return;const Int anchor=at(x);Int span=last()-first();
        followActive_=false;
        if(bitScale_){const auto pivot=atlasBitCoordinate(anchor);qint64 width=atlasBitCoordinate(last())-atlasBitCoordinate(first());if(steps>0)width>>=std::min(steps,8);else width<<=std::min(-steps,8);width=std::max(qint64(1),width);const int fraction=std::clamp(int((x-plot().left())*1000000/plot().width()),0,1000000);const auto low=pivot-(Int(width)*fraction/1000000).convert_to<qint64>();viewport(atlasBitInteger(low),atlasBitInteger(low+width));requestSoon();return;}
        if(steps>0)span>>=std::min(steps,8);else span<<=std::min(-steps,8);if(span<1)span=1;
        const int fraction=std::clamp(int((x-plot().left())*1000000/plot().width()),0,1000000);
        const Int a=anchor-span*fraction/1000000;viewport(a,a+span);requestSoon();
    }
protected:
    void showEvent(QShowEvent* event)override{QWidget::showEvent(event);QTimer::singleShot(0,this,[this]{fetch();});}
    void paintEvent(QPaintEvent*)override{
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);p.fillRect(rect(),QColor("#03141b"));const auto area=plot();
        p.setPen(QColor("#a8dbdf"));QFont f=font();f.setPixelSize(12);p.setFont(f);
        const auto totals=snapshot_.value("totals").toObject();int lx=14,ly=int(area.bottom())+(bitScale_?154:54);
        for(size_t s=0;s<5;++s){const QString label=stageTitle(s)+" "+QString::number(totals.value(pgn::wallet::AtlasStates[s]).toObject().value("tickets").toInteger());p.setPen(color(s));const int w=p.fontMetrics().horizontalAdvance(label)+22;if(lx+w>width()-10){lx=14;ly+=15;}p.drawEllipse(QPointF(lx+3,ly-3),3,3);p.drawText(lx+11,ly,label);lx+=w;}
        hits_.clear();p.save();p.setClipRect(area);const auto lanes=visibleStages();const qreal row=area.height()/lanes.size();std::array<int,5> lane{-1,-1,-1,-1,-1};
        for(qsizetype i=0;i<lanes.size();++i){lane[lanes[i]]=int(i);p.fillRect(QRectF(area.left(),area.top()+i*row,area.width(),row-2),QColor(9,33,42));}
        if(!snapshot_.isEmpty()){
            const Int begin=first(),finish=last();
            const auto bins=snapshot_.value("bins").toArray();
            // At overview scale use short density bands, rather than hundreds
            // of full-height needles. Four exact native bins form one cell;
            // positions add, but ticket counts must not (a ticket may cross bins).
            if(snapshot_.value("details_truncated").toBool())for(qsizetype i=0;i<bins.size();i+=4){
                const auto left=bins[i].toObject(),right=bins[std::min(i+3,bins.size()-1)].toObject();
                const Int a=pgn::wallet::atlasInteger(left.value("start")),b=pgn::wallet::atlasInteger(right.value("end"));if(a>=finish||b<=begin)continue;
                const double x1=pixel(std::max(a,begin)),x2=pixel(std::min(b,finish));
                for(size_t s=0;s<5;++s){if(lane[s]<0)continue;Int occupied{};
                    for(qsizetype j=i;j<std::min(i+4,bins.size());++j)occupied+=pgn::wallet::atlasInteger(bins[j].toObject().value("stages").toObject().value(pgn::wallet::AtlasStates[s]).toObject().value("positions"));
                    if(occupied==0)continue;const double fraction=(occupied*1000000/(b-a)).convert_to<double>()/1000000.;
                    const qreal h=std::min(qreal(20),row-8),cy=area.top()+(lane[s]+.5)*row;
                    const QRectF cell(x1,cy-h/2,std::max(1.,x2-x1-2),h);
                    p.save();p.setOpacity(.4+.6*std::sqrt(std::clamp(fraction,0.,1.)));p.setPen(Qt::NoPen);p.setBrush(color(s));p.drawRoundedRect(cell,3,3);p.restore();
                    hits_.append({QRectF(x1,area.top()+lane[s]*row,std::max(1.,x2-x1),row-2),QJsonObject{{"atlas_bin",true},{"start",left.value("start")},{"end",right.value("end")},{"stage",pgn::wallet::AtlasStates[s]}}});
                }
            }
            // The first100 details are a bounded response, not a representative
            // sample. Draw whole-schedule bins until all visible details fit.
            QSet<QString> drawn;
            if(!snapshot_.value("details_truncated").toBool())for(const auto& entry:snapshot_.value("details").toArray()){
                const auto item=entry.toObject();const Int a=pgn::wallet::atlasInteger(item.value("start")),b=pgn::wallet::atlasInteger(item.value("end"));if(a>=finish||b<=begin)continue;
                const size_t s=stageIndex(stageOf(item));if(s==5)continue;drawn.insert(item.value("request").toString());const auto fill=tint(item.value("request").toString(),s);
                const double x1=pixel(std::max(a,begin)),x2=pixel(std::min(b,finish));
                if(lane[s]<0)continue;
                if(x2-x1<14||row<26){
                    const QPointF center((x1+x2)/2,area.top()+(lane[s]+.5)*row);p.setPen(QPen(item.value("request")==selected_?QColor("#ffffff"):fill,item.value("request")==selected_?2:1));p.setBrush(fill);const qreal side=std::clamp(x2-x1-1,2.,8.);p.drawRoundedRect(QRectF(center.x()-side/2,center.y()-4,side,8),std::min(2.,side/2),2);
                    hits_.append({QRectF(center.x()-6,area.top()+lane[s]*row,12,row-2),item});continue;
                }
                const qreal h=std::min(qreal(28),row-8);const QRectF box(x1,area.top()+(lane[s]+.5)*row-h/2,x2-x1,h);
                const auto publicName=item.value("public_attribution").toObject().value("name").toString();const auto checked=canonicalPublicName(publicName);
                const auto owner=checked&&!checked->isEmpty()?*checked:QString("Unnamed miner");
                const auto label=box.width()<54?QString{}:"#"+item.value("ticket_number").toString()+(box.width()>150?" · "+owner:QString{});
                drawRangeTile(p,box,fill,label,{},std::nullopt,item.value("request")==selected_);hits_.append({box,item});
            }
            // Table tickets the native details do not list still show, in the table's stage.
            if(tableStagesApply())for(const auto& entry:tableStages_){
                const auto item=entry.toObject();if(drawn.contains(item.value("request").toString()))continue;
                const Int a=pgn::wallet::atlasInteger(item.value("start")),b=pgn::wallet::atlasInteger(item.value("end"));if(b<=a||a>=finish||b<=begin)continue;
                const size_t s=stageIndex(item.value("stage").toString());if(s==5||lane[s]<0)continue;const auto fill=tint(item.value("request").toString(),s);
                const double x1=pixel(std::max(a,begin)),x2=pixel(std::min(b,finish));
                const QPointF center((x1+x2)/2,area.top()+(lane[s]+.5)*row);const bool chosen=item.value("request")==selected_;
                p.setPen(QPen(chosen?QColor("#ffffff"):fill,chosen?2:1));p.setBrush(fill);const qreal side=std::clamp(x2-x1-1,2.,8.);
                p.drawRoundedRect(QRectF(center.x()-side/2,center.y()-4,side,8),std::min(2.,side/2),2);
                hits_.append({QRectF(center.x()-6,area.top()+lane[s]*row,12,row-2),item});
            }
        }
        p.restore();p.setPen(QPen(QColor("#27515d"),1));
        if(!bitScale_)for(int i=0;i<=4;++i){const qreal x=area.left()+area.width()*i/4;p.drawLine(QPointF(x,area.top()),QPointF(x,area.bottom()+5));}
        p.setPen(QColor("#b2d8de"));f.setPixelSize(12);p.setFont(f);
        if(first_.isEmpty())p.drawText(QRectF(area.left(),area.bottom()+8,area.width(),18),Qt::AlignLeft,"Loading verified ticket ranges…");
        else if(bitScale_){
            const Int origin=pgn::wallet::atlasInteger(snapshot_.value("range_origin"));
            const Int ticketWidth=pgn::wallet::atlasInteger(snapshot_.value("ticket_width"));
            const QRectF row(area.left(),area.bottom()+7,area.width(),18);
            p.drawText(row,Qt::AlignLeft,ticketAtlasNumberLabel(first(),origin,ticketWidth));
            p.drawText(row,Qt::AlignRight,ticketAtlasNumberLabel(last()-1,origin,ticketWidth));
            f.setPixelSize(11);p.setFont(f);QJsonArray ticks;
            const int low=boost::multiprecision::msb(first())+1,high=boost::multiprecision::msb(Int(last()-1))+1;
            const qreal labelAngle=area.width()/std::max(1,high-low+1)<32?90:65;
            for(int bit=low;bit<=high;++bit){const Int boundary=std::max(first(),Int(Int(1)<<(bit-1)));const qreal x=pixel(boundary);p.setPen(QColor("#27515d"));p.drawLine(QPointF(x,area.top()),QPointF(x,area.bottom()+5));p.setPen(QColor("#b2d8de"));p.drawText(QRectF(x-12,area.bottom()+31,30,17),Qt::AlignCenter,QString::number(bit));p.save();p.translate(x,area.bottom()+58);p.rotate(labelAngle);p.drawText(QPointF(0,0),atlasScientificLabel(boundary));p.restore();ticks.append(QJsonObject{{"bits",bit},{"position",text(boundary)},{"scientific",atlasScientificLabel(boundary)}});}
            const qreal x=area.right();p.setPen(QColor("#537f8a"));p.drawLine(QPointF(x,area.top()),QPointF(x,area.bottom()+5));p.setPen(QColor("#b2d8de"));p.save();p.translate(x-1,area.bottom()+58);p.rotate(90);p.drawText(QPointF(0,0),atlasScientificLabel(last()));p.restore();setProperty("pgn_ticket_atlas_bit_ticks",ticks);
        }else{
            const Int span=last()-first();
            const Int origin=pgn::wallet::atlasInteger(snapshot_.value("range_origin"));
            const Int ticketWidth=pgn::wallet::atlasInteger(snapshot_.value("ticket_width"));
            const auto firstTicket=ticketAtlasNumberLabel(first(),origin,ticketWidth);
            const auto lastTicket=ticketAtlasNumberLabel(last()-1,origin,ticketWidth);
            const bool oneTicket=firstTicket==lastTicket;
            const auto draw=[&](const QString& label,qreal center,qreal top){
                const qreal w=std::min(area.width(),qreal(p.fontMetrics().horizontalAdvance(label)+2));
                const qreal x=std::clamp(center-w/2,area.left(),area.right()-w);
                p.drawText(QRectF(x,top,w,17),Qt::AlignCenter,label);
            };
            const int labelWidth=std::max({p.fontMetrics().horizontalAdvance(axisLabel(first(),span)),
                p.fontMetrics().horizontalAdvance(axisLabel(last(),span)),p.fontMetrics().horizontalAdvance(lastTicket)})+32;
            const int divisions=area.width()>labelWidth*4?4:area.width()>labelWidth*2?2:1;
            if(oneTicket)draw(firstTicket,area.center().x(),area.bottom()+7);
            QString previousTicket;
            for(int i=0;i<=divisions;++i){
                const Int position=first()+span*i/divisions;
                const qreal x=area.left()+area.width()*i/divisions;
                const auto ticket=i==divisions?lastTicket:ticketAtlasNumberLabel(position,origin,ticketWidth);
                if(!oneTicket&&ticket!=previousTicket&&(i==divisions||ticket!=lastTicket))
                    draw(ticket,x,area.bottom()+7);
                previousTicket=ticket;
                draw(axisLabel(position,span),x,area.bottom()+24);
            }
        }
    }
    void wheelEvent(QWheelEvent* e)override{if(plot().contains(e->position())){zoom(e->angleDelta().y()>0?1:-1,e->position().x());e->accept();}else e->ignore();}
    void mousePressEvent(QMouseEvent* e)override{if(e->button()==Qt::LeftButton&&plot().contains(e->position())&&!snapshot_.isEmpty()){dragging_=true;pressed_=e->position().toPoint();pressedFirst_=first();pressedLast_=last();pressedBitScale_=bitScale_;setCursor(Qt::ClosedHandCursor);e->accept();}else QWidget::mousePressEvent(e);}
    void mouseMoveEvent(QMouseEvent* e)override{if(dragging_){const int dx=e->position().toPoint().x()-pressed_.x();if(pressedBitScale_){const auto a=atlasBitCoordinate(pressedFirst_),b=atlasBitCoordinate(pressedLast_);const auto delta=(Int(b-a)*dx/int(std::max(1.,plot().width()))).convert_to<qint64>();viewport(atlasBitInteger(a-delta),atlasBitInteger(b-delta));}else{const Int delta=(pressedLast_-pressedFirst_)*dx/int(std::max(1.,plot().width()));viewport(pressedFirst_-delta,pressedLast_-delta);}e->accept();}else QWidget::mouseMoveEvent(e);}
    void mouseReleaseEvent(QMouseEvent* e)override{if(!dragging_){QWidget::mouseReleaseEvent(e);return;}dragging_=false;setCursor(Qt::OpenHandCursor);
        if((e->position().toPoint()-pressed_).manhattanLength()<6){const QPair<QRectF,QJsonObject>* nearest=nullptr;qreal least=0;
            for(const auto& hit:hits_)if(hit.first.contains(e->position())){const auto away=std::abs(hit.first.center().x()-e->position().x());if(!nearest||away<least){nearest=&hit;least=away;}}
            if(nearest){
                if(bitScale_)status_->setText("Zoom in to open one ticket");
                else if(nearest->second.value("atlas_bin").toBool())inspectTicket((at(e->position().x())-pgn::wallet::atlasInteger(snapshot_.value("range_origin")))/pgn::wallet::atlasInteger(snapshot_.value("ticket_width"))+1);
                else selectTicket(nearest->second);
                return;
            }
        }
        requestSoon();e->accept();
    }
    void mouseDoubleClickEvent(QMouseEvent* e)override{e->accept();}
public:
    void prepareStartup(){startupWarm_=true;fetch();}
    explicit TicketAtlasView(Reader reader,QWidget* parent=nullptr):QWidget(parent),reader_(std::move(reader)){
        setObjectName("pgn-ticket-atlas");setMinimumHeight(172);setMaximumHeight(320);setCursor(Qt::OpenHandCursor);
        setFont(QFont("Segoe UI",10));
        setStyleSheet("QWidget#pgn-ticket-atlas{background:#03141b;border:1px solid #27515d;border-radius:8px;} QPushButton{color:#bce8e7;background:#0b2e36;border:1px solid #386674;border-radius:5px;padding:3px 9px;font:12px 'Segoe UI';} QPushButton:hover{background:#174d54;border-color:#65d4c7;} QPushButton:pressed{background:#20645f;} QLabel{color:#a8cdd4;font-family:'Segoe UI';}");
        auto* controls=new QHBoxLayout;controls->setContentsMargins(12,7,12,0);auto* caption=new QLabel("TICKET ATLAS");caption->setStyleSheet("font-weight:600;color:#bfe6e7");controls->addWidget(caption);domain_=new QLabel("Network search domain");domain_->setStyleSheet("color:#a8cdd4");controls->addWidget(domain_,1);
        auto* history=new QPushButton("All tickets");history->setObjectName("pgn-atlas-history");history->setToolTip("Every ticket done so far, from the first one to the newest");
        auto* active=new QPushButton("Active area"),*all=new QPushButton("Network domain"),*minus=new QPushButton("−"),*plus=new QPushButton("+");active->setObjectName("pgn-atlas-active");all->setObjectName("pgn-atlas-overview");
        active->setToolTip("From a few tickets before the first missing one to the newest");
        for(auto* button:{history,active,all,minus,plus}){button->setMaximumHeight(26);controls->addWidget(button);}plus->setFixedWidth(30);minus->setFixedWidth(30);
        auto* layout=new QVBoxLayout(this);layout->setContentsMargins(0,0,0,3);layout->addStretch();layout->addLayout(controls);status_=new QLabel("Reading the authenticated ticket map…");status_->setWordWrap(true);status_->setStyleSheet("color:#92bac6;font-size:12px");layout->addWidget(status_);layout->setStretch(0,1);
        connect(history,&QPushButton::clicked,this,[this]{focusHistory();});connect(active,&QPushButton::clicked,this,[this]{focusActive();});connect(all,&QPushButton::clicked,this,[this]{focusNetworkDomain();});
        connect(plus,&QPushButton::clicked,this,[this]{zoom(1,plot().center().x());});connect(minus,&QPushButton::clicked,this,[this]{zoom(-1,plot().center().x());});
        debounce_.setSingleShot(true);debounce_.setInterval(120);connect(&debounce_,&QTimer::timeout,this,[this]{fetch();});poll_.setInterval(5000);connect(&poll_,&QTimer::timeout,this,[this]{if(readable())fetch();});poll_.start();
    }
    void focusActive(){followActive_=true;wholeHistory_=false;setProperty("pgn_ticket_atlas_whole_history",false);fitActiveArea(true);}
    // Alex 20 Dec 2026: every ticket done so far, from the first one to the newest, still following new tickets.
    void focusHistory(){followActive_=true;wholeHistory_=true;setProperty("pgn_ticket_atlas_whole_history",true);fitActiveArea(true);}
    // The view starts this far back once the coverage summary names the first missing ticket; a zoom or a drag by hand is kept.
    void setSettledFrom(std::optional<Int> from){
        if(from==settledFrom_)return;settledFrom_=from;setProperty("pgn_ticket_atlas_settled_from",from?QString::fromStdString(from->str()):QString());
        if(followActive_&&fitActiveArea(true))autoFocused_=true;
        readDrawEnd();
    }
    void focusNetworkDomain(){
        if(snapshot_.isEmpty())return;
        followActive_=false;
        viewport(pgn::wallet::atlasInteger(snapshot_.value("range_origin")),pgn::wallet::atlasInteger(snapshot_.value("range_limit")));
        requestSoon();
    }
    void observeAuditExtent(const QJsonArray& rows,bool notify=true){
        if(rows.isEmpty())return;
        activityBounds_.reset();
        for(const auto& entry:rows){
            const auto row=entry.toObject();
            if(!row.value("start").isString()||!row.value("end").isString())continue;
            const Int a=pgn::wallet::atlasInteger(row.value("start")),b=pgn::wallet::atlasInteger(row.value("end"));
            if(a<=0||b<=a)continue;
            if(activityBounds_)activityBounds_=std::pair{std::min(a,activityBounds_->first),std::max(b,activityBounds_->second)};
            else activityBounds_=std::pair{a,b};
        }
        if(!autoFocused_){if(followActive_)autoFocused_=fitActiveArea(true,notify);}
        else if(followActive_)fitActiveArea(false,notify);
    }
    // rows: {request,start,end,ticket_number,stage} of the table page, stage from ticketStageForTicket.
    // `whole`: the first page of all the tickets, with nothing filtered out of it.
    void setTableStages(const QJsonArray& rows,const QString& genesis,bool whole=true){
        tableWhole_=whole;if(rows==tableStages_&&genesis==tableStagesGenesis_)return;
        // Counted for the replay of a new block: the bar is told only what changed (Alex, 22 Dec 2026).
        setProperty("pgn_ticket_atlas_table_stages_sent",property("pgn_ticket_atlas_table_stages_sent").toInt()+1);
        tableStages_=rows;tableStagesGenesis_=genesis;tableStageOf_.clear();
        tableCommitted_.clear();tableReserved_.clear();tableBounds_.reset();
        for(const auto& entry:rows){const auto row=entry.toObject();tableStageOf_.insert(row.value("request").toString(),row.value("stage").toString());
            if(row.value("shade")=="audits_committed")tableCommitted_.insert(row.value("request").toString());
            if(row.value("shade")=="reserved")tableReserved_.insert(row.value("request").toString());
            if(row.value("start").isString()&&row.value("end").isString()){const Int a=pgn::wallet::atlasInteger(row.value("start")),b=pgn::wallet::atlasInteger(row.value("end"));
                if(a>0&&b>a)tableBounds_=tableBounds_?std::pair{std::min(a,tableBounds_->first),std::max(b,tableBounds_->second)}:std::pair{a,b};}}
        setProperty("pgn_ticket_atlas_table_stages",rows);update();
        // Alex 20 Dec 2026: the bar ends at the newest ticket at once, never only at the next block.
        if(autoFocused_&&followActive_)fitActiveArea(false);
        if(embedded_)notifyViewport();
    }
    // The colour the rail gives this ticket; invalid when the rail does not draw it.
    QColor ticketColor(const QString& request)const{
        if(tableStagesApply()){const auto found=tableStageOf_.constFind(request);if(found!=tableStageOf_.cend()){const auto s=stageIndex(*found);return s<5?tint(request,s):QColor{};}}
        for(const auto& entry:snapshot_.value("details").toArray())if(entry.toObject().value("request")==request){const auto s=stageIndex(entry.toObject().value("stage").toString());return s<5?color(s):QColor{};}
        return {};
    }
    void setSelected(QString id,const QJsonObject& ticket={}){selected_=std::move(id);if(!ticket.isEmpty())selectedTicket_=ticket;setProperty("pgn_ticket_atlas_selected",selected_);update();if(embedded_)notifyViewport();}
    void embed(){embedded_=true;hide();QTimer::singleShot(0,this,[this]{fetch();});}
    void embeddedCommand(const QJsonObject& command){
        const auto action=command.value("action").toString();
        if(action=="near"){ // the pointer moves on: only the last page asked for matters
            static const QRegularExpression ticketNumber("^[1-9][0-9]{0,17}$");const auto number=command.value("ticket_number").toString();
            if(ticketNumber.match(number).hasMatch()){pageWanted_=(number.toLongLong()-1)/PageTickets;readPage();}
            return;
        }
        if(action=="active")focusActive();
        else if(action=="history")focusHistory();
        else if(action=="ticket"&&!snapshot_.isEmpty()){
            static const QRegularExpression ticketNumber("^[1-9][0-9]{0,18}$");const auto number=command.value("ticket_number").toString();
            if(ticketNumber.match(number).hasMatch())inspectTicket(Int(number.toStdString()));
        }
        else if(action=="overview")focusNetworkDomain();
        else if(action=="zoom")zoom(std::clamp(command.value("steps").toInt(),-4,4),plot().left()+plot().width()*std::clamp(command.value("x_ppm").toInt(500000),0,1000000)/1000000.);
        else if(action=="shift"&&!snapshot_.isEmpty()){
            followActive_=false;
            const int delta=std::clamp(command.value("delta_ppm").toInt(),-1000000,1000000);
            embeddedPanSequence_=command.value("pan_sequence").toInt();
            if(bitScale_){const auto a=atlasBitCoordinate(first()),b=atlasBitCoordinate(last()),d=(Int(b-a)*delta/1000000).convert_to<qint64>();viewport(atlasBitInteger(a+d),atlasBitInteger(b+d));}
            else{const Int d=(last()-first())*delta/1000000;viewport(first()+d,last()+d);}requestSoon();
        }else if(action=="inspect"){
            const auto id=command.value("request").toString();
            for(const auto& entry:snapshot_.value("details").toArray()){
                const auto row=entry.toObject();
                if(row.value("request")==id){selectTicket(row);return;}
            }
            static const QRegularExpression requestId("^[0-9a-f]{64}$");
            static const QRegularExpression ticketNumber("^[1-9][0-9]{0,37}$");
            const auto number=command.value("ticket_number").toString();
            if(inspect&&requestId.match(id).hasMatch()&&ticketNumber.match(number).hasMatch())choose(id,number);
        }
        notifyViewport();
    }
    // Same inspection-point convention as the reused community renderer. An
    // empty identity addresses an aggregate cell, never an arbitrary ticket.
    QPointF inspectionPoint(const QString& id={})const{for(const auto& hit:hits_)if(id.isEmpty()?hit.second.value("atlas_bin").toBool():hit.second.value("request")==id)return hit.first.center();return {-1,-1};}
    QJsonObject auditProjection(const QJsonArray& audits,QWidget* surface)const{
        QJsonObject result;if(!surface||first_.isEmpty()||surface->width()<1||surface->height()<1)return result;
        if(startupWarm_&&(!autoFocused_||readFirst_!=first_||readLast_!=last_))return result;
        if(embedded_){auto map=snapshot_;map.insert("start",first_);map.insert("end",last_);map.insert("bit_scale",bitScale_);map.insert("pan_sequence",embeddedPanSequence_);map.insert("selected",selected_);
            if(!selected_.isEmpty()&&selectedTicket_.value("request")==selected_)map.insert("selected_ticket",QJsonObject{{"request",selected_},{"start",selectedTicket_.value("start")},{"end",selectedTicket_.value("end")}});
            // One stage mapping and one palette for the rail and the table.
            map.insert("stage_palette",ticketStagePalette());
            if(tableStagesApply())map.insert("ticket_stages",tableStages_);
            QJsonObject reportStages;
            for(const auto& entry:audits){const auto row=entry.toObject();const auto id=row.value("request_id").toString();
                if(!id.isEmpty()&&row.value("jobs").isArray())reportStages.insert(id,ticketStageForReport(row));}
            map.insert("report_stages",reportStages);
            if(!pages_.isEmpty()&&pagesGenesis_==snapshot_.value("genesis").toString()){QJsonArray kept;for(const auto& page:pages_)kept.append(page);map.insert("ticket_pages",kept);}
            result.insert("__atlas",map);}
        auto rows=audits;if(rows.isEmpty()){const auto details=snapshot_.value("details").toArray();for(int i=0;i<4&&!details.isEmpty();++i){auto row=details[std::min(details.size()-1,qsizetype(i)*details.size()/4)].toObject();row.insert("request_id",row.value("request"));rows.append(row);}}
        for(const auto& entry:rows){const auto row=entry.toObject();if(!row.value("start").isString()||!row.value("end").isString())continue;
            const Int a=pgn::wallet::atlasInteger(row.value("start")),b=pgn::wallet::atlasInteger(row.value("end"));if(b<=a)continue;const Int midpoint=a+(b-a)/2;
            auto point=inspectionPoint(row.value("request_id").toString());if(point.x()<0)point=QPointF(std::clamp(pixel(midpoint),plot().left(),plot().right()),plot().center().y());
            const auto mapped=surface->mapFromGlobal(mapToGlobal(point.toPoint()));
            const QJsonObject endpoint{{"x",std::clamp(double(mapped.x())/surface->width(),0.,1.)},{"y",std::clamp(double(mapped.y())/surface->height(),1.01,3.)}};
            result.insert(row.value("request_id").toString(),QJsonObject{{"source",endpoint},{"target",endpoint},{"outside",midpoint<first()||midpoint>=last()}});
        }return result;
    }
};
}
