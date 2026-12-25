#pragma once
#include "ui/counter_motion.h"
#include "ui/position_formats.h"
#include "ui/ticket_productivity.h"
#include "ui/observed_ticket_productivity.h"
#include "ui/network_mining_summary.h"
#include "ui/network_power.h"
#include <QDateTime>
#include <QElapsedTimer>
#include <QTimer>
#include <QWidget>
#include <QScrollBar>
#include <QWheelEvent>
#include <QSignalBlocker>
#include <QPainter>
#include <QPushButton>
#include <QJsonObject>
#include <QJsonArray>
#include <QHelpEvent>
#include <QContextMenuEvent>
#include <QToolTip>
#include <QMenu>
#include <QClipboard>
#include <QGuiApplication>
#include <algorithm>
#include <cmath>
#include <functional>
namespace pgn::ui {
class MiningSessionSummary final:public QWidget {
    QJsonObject ticket_,session_,history_,context_,productivity_;QRectF trackedRect_,timingRect_,rosettesRect_;QString scopeKey_{"session"};QPushButton *ticketButton_,*sessionButton_,*historyButton_;
    QElapsedTimer received_;QScrollBar* scroll_{};
    QElapsedTimer productivityClock_;ObservedTicketProductivity observedProductivity_;
    QJsonObject coreMetrics_;
    QString coreGenesis_,networkTipHash_;
    qint64 networkTipHeight_{-1};
    qint64 networkTickets_{-1},confirmedTickets_{-1};
    QJsonObject networkGoldState_;
    // The miners of the grey rows of tab 02 and those rows; -1: not read yet. Older than two minutes (tab 02 left on
    // another page), they are not shown any more.
    qint64 searchingMiners_{-1},searchingTickets_{};QElapsedTimer searchingRead_;
    // What the cards at work compute, and the miners who handed in a report since the first ticket; -1: not known yet.
    std::optional<double> networkPower_;qint64 minersSoFar_{-1};QRectF powerRect_,minersRect_,activeRect_;
    QElapsedTimer coreReceived_;
    // Historical display only. Neither cached rows nor their date imply live audit availability.
    QJsonArray verifiedRows_;
    QString verifiedUtc_;
    bool coreBound_{},coreDelayed_{},networkTipKnown_{};
    // 20A: the counters that an event moves (a rosette found, a range finished, a block). Positions, tests and times run
    // all the time: they never roll.
    CounterMotion counts_{this};
    struct Line {QString key,label,value;QRectF rect;QColor color;QFont font;};
    QVector<Line> moving_;QRectF rowsArea_;
    static bool counted(const QString& label){
        static const QSet<QString> all{"Ranges computed","Local ranges","Gold","Silver","Bronze","Rust","Largest gap","Gold blocks","Network tickets","Confirmed tickets","Active miners","All-time miners"};
        return all.contains(label);
    }
    void paintLine(QPainter& p,const Line& line)const{
        const auto gesture=counts_.gesture(line.key);
        if(gesture){p.setRenderHint(QPainter::Antialiasing);counterLight(p,line.rect.adjusted(-4,0,4,0),line.color,gesture->light);p.setRenderHint(QPainter::Antialiasing,false);}
        p.setFont(line.font);const auto metrics=p.fontMetrics();const int usable=int(line.rect.width());
        const int vw=std::min(int(usable*.68),std::max(34,metrics.horizontalAdvance(line.value)+4));
        p.setPen(QColor("#9fc7c3"));p.drawText(line.rect.adjusted(0,0,-vw-6,0),Qt::AlignLeft|Qt::AlignVCenter,metrics.elidedText(line.label,Qt::ElideRight,std::max(1,usable-vw-6)));
        const auto shown=metrics.elidedText(line.value,Qt::ElideMiddle,usable);
        if(gesture&&gesture->rolled<1&&shown==line.value){motion::rollText(p,line.rect,gesture->from,shown,gesture->rolled,line.color,true);return;}
        p.setPen(line.color);p.drawText(line.rect,Qt::AlignRight|Qt::AlignVCenter,shown);
    }
    void clearNetworkMetrics(){
        coreMetrics_={};coreReceived_.invalidate();coreDelayed_=false;
        verifiedRows_={};verifiedUtc_.clear();
    }
    void markNetworkMetricsDelayed(){
        coreDelayed_=!coreMetrics_.isEmpty();
        if(coreMetrics_.contains("gateway_audit_backlog"))
            coreMetrics_.insert("gateway_audit_backlog",QJsonValue::Null);
    }
    void setNetworkGenesis(const QString& genesis){
        if(genesis.isEmpty()||genesis==coreGenesis_)return;
        clearNetworkMetrics();coreGenesis_=genesis;counts_.forget();
        networkGoldState_={};searchingMiners_=-1;networkPower_.reset();minersSoFar_=-1;
        networkTipHash_.clear();networkTipHeight_=-1;
        networkTipKnown_=false;
    }
    QJsonObject networkSummary()const{const auto sourceGenesis=context_.value("genesis").toString();if(coreBound_&&!sourceGenesis.isEmpty()&&sourceGenesis!=coreGenesis_)return {{"available",false},{"rows",QJsonArray{}}};return coreBound_?networkMiningCoreSummary(coreMetrics_,coreGenesis_,coreReceived_.isValid()?coreReceived_.elapsed():90001):networkMiningSummary(context_,received_.isValid()?received_.elapsed():0);}
    const QJsonObject& scope()const{return scopeKey_=="ticket"?ticket_:scopeKey_=="history"?history_:session_;}
    static QString scalar(const QJsonObject& object,const char* key){return object.contains(key)?object.value(key).toVariant().toString():QString("—");}
    QStringList values()const{
        if(scope().value("statistics").toObject().isEmpty())return QStringList(11,QString("—"));
        const auto& data=scope();const auto statistics=data.value("statistics").toObject(),medals=statistics.value("rosette_counts").toObject();
        const double seconds=scalar(data,"active_time_ns").toDouble()/1e9;const auto secs=qint64(seconds);const auto best=data.value("best").toArray();
        const bool audit=scopeKey_=="ticket"&&context_.value("work_role")=="audit";
        const auto medal=[&](const char* key){
            if(audit)return QString("—");
            if(scopeKey_=="history"&&QString(key)=="gold"&&data.contains("distinct_gold_discoveries"))
                return scalar(data,"distinct_gold_discoveries");
            return medals.contains(key)?scalar(medals,key):QString(key)=="gold"?scalar(statistics,"at_or_above_target"):QString("—");
        };
        const auto measured=data.value("completed_timed_tickets").toVariant().toLongLong();bool nsOk=false;
        const auto elapsed=data.value("completed_compute_time_ns").toString().toDouble(&nsOk);
        const QString average=!audit&&measured>0&&nsOk&&std::isfinite(elapsed)&&elapsed>0?QString::number(elapsed/1e9/measured,'f',1)+" s":QString("—");
        return {scalar(data,"completed_tickets"),scalar(data,"ticket_count"),positionFormats(scalar(data,"positions")).decimal,positionFormats(scalar(data,"tests")).decimal,data.contains("active_time_ns")?QString("%1:%2:%3").arg(secs/3600,2,10,QChar('0')).arg(secs/60%60,2,10,QChar('0')).arg(secs%60,2,10,QChar('0')):QString("—"),average,medal("gold"),medal("silver"),medal("bronze"),medal("rust"),best.isEmpty()?QString("—"):QString::number(best.first().toObject().value("gap").toInt())};
    }

    void mode(const QString& selected){scopeKey_=selected;counts_.forget();ticketButton_->setChecked(selected=="ticket");sessionButton_->setChecked(selected=="session");historyButton_->setChecked(selected=="history");setProperty("pgn_summary_scope",selected);describe();update();if(onScopeChanged)onScopeChanged(selected);}
    void describe(){setProperty("pgn_summary_statistics",scope());setToolTip(QString{});setProperty("pgn_summary_range_start",context_.value("start").toString());setProperty("pgn_summary_range_end",context_.value("end").toString());}

public:
    static constexpr int CompactWidth=150;
    std::function<void(const QString&)> onScopeChanged;
    QString selectedScope()const{return scopeKey_;}
    // Wide enough for its longest lines, so that neither a label nor the three buttons are cut while the panel has room.
    QSize sizeHint()const override{
        QFont font("Consolas");font.setPixelSize(13);const QFontMetrics line(font);int wide=0;
        for(const auto& [label,value]:{std::pair{"All-time miners","8888"},std::pair{"Network power","≈ 888.8 Tpos/s"},std::pair{"Avg search/range","88h 88m"}})
            wide=std::max(wide,line.horizontalAdvance(QString::fromUtf8(label))+line.horizontalAdvance(QString::fromUtf8(value)));
        return {wide+10+16+12,0};  // gap and margin of a row, side margins, scroll bar
    }
    void presentTicket(const QJsonObject& ticket){ticket_=ticket;describe();update();}
    explicit MiningSessionSummary(QWidget* parent=nullptr):QWidget(parent){
        setObjectName("pgn-session-statistics");setMinimumSize(CompactWidth,0);setSizePolicy(QSizePolicy::Preferred,QSizePolicy::Ignored);ticketButton_=new QPushButton("Ticket",this);ticketButton_->setObjectName("pgn-summary-ticket");sessionButton_=new QPushButton("Session",this);historyButton_=new QPushButton("History",this);sessionButton_->setObjectName("pgn-summary-session");historyButton_->setObjectName("pgn-summary-history");for(auto* button:{ticketButton_,sessionButton_,historyButton_}){button->setCheckable(true);button->setAutoExclusive(true);button->setStyleSheet("QPushButton{background:#08232b;color:#9fc8c3;border:1px solid #23474b;border-radius:6px;font:600 12px 'Segoe UI';padding:0 6px;min-height:0;} QPushButton:checked{background:#0c2a2c;color:#eafff5;border-color:#3fb89a;} QPushButton:hover{border-color:#3fb89a;}");}connect(ticketButton_,&QPushButton::clicked,this,[this]{mode("ticket");});connect(sessionButton_,&QPushButton::clicked,this,[this]{mode("session");});connect(historyButton_,&QPushButton::clicked,this,[this]{mode("history");});scroll_=new QScrollBar(Qt::Vertical,this);scroll_->setObjectName("pgn-summary-scroll");scroll_->setSingleStep(22);scroll_->setStyleSheet("QScrollBar:vertical{background:#071b22;width:9px;border:0;}QScrollBar::handle:vertical{background:#387b78;min-height:22px;border-radius:4px;}QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0;}");connect(scroll_,&QScrollBar::valueChanged,this,[this]{update();});mode("session");
        auto* freshness=new QTimer(this);freshness->setInterval(1000);connect(freshness,&QTimer::timeout,this,[this]{const bool available=networkSummary().value("available").toBool();if(property("pgn_network_summary_available").toBool()!=available)update();});freshness->start();
    }
    void present(const QJsonObject& session,const QJsonObject& history,const QJsonObject& context){session_=session;history_=history;context_=context;received_.start();describe();update();}
    void observeNetworkTip(const QString& genesis,const QString& hash,qint64 height){
        setNetworkGenesis(genesis);
        networkTipKnown_=!genesis.isEmpty()&&!hash.isEmpty()&&height>=0;
        if(networkTipKnown_){
            const auto cachedHeight=coreMetrics_.value("height").toInteger(-1);
            const bool changedBranch=height<networkTipHeight_||
                (height==networkTipHeight_&&hash!=networkTipHash_)||
                (height==cachedHeight&&coreMetrics_.value("bestblockhash")!=hash);
            if(changedBranch)clearNetworkMetrics();
            networkTipHash_=hash;networkTipHeight_=height;
        }
        if(!coreMetrics_.isEmpty()&&(!networkTipKnown_||
           coreMetrics_.value("bestblockhash")!=networkTipHash_))markNetworkMetricsDelayed();
        update();
    }
    void presentNetworkMetrics(const QJsonObject& metrics,const QString& genesis){
        coreBound_=true;if(coreGenesis_.isEmpty())coreGenesis_=genesis;
        if(metrics.isEmpty()&&genesis==coreGenesis_){
            if(networkTipKnown_)markNetworkMetricsDelayed();
            else clearNetworkMetrics();
            update();
            return;
        }
        const auto height=metrics.value("height").toInteger(-1);
        const bool matchesTip=networkTipKnown_&&height==networkTipHeight_&&
            metrics.value("bestblockhash")==networkTipHash_;
        const auto summary=networkMiningCoreSummary(metrics,genesis);
        if(genesis==coreGenesis_&&summary.value("available").toBool()&&
           (!networkTipKnown_||height!=networkTipHeight_||matchesTip)&&
           height>=coreMetrics_.value("height").toInteger(-1)){
            coreMetrics_=metrics;coreReceived_.start();
            verifiedRows_=summary.value("rows").toArray();
            verifiedUtc_=QDateTime::currentDateTimeUtc().toString("yyyy-MM-dd HH:mm:ss");
            coreDelayed_=networkTipHeight_>=0&&!matchesTip;
        }else coreDelayed_=!coreMetrics_.isEmpty();
        update();
    }
    void presentProductivity(const QJsonArray& devices,const QString& width){if(!productivityClock_.isValid())productivityClock_.start();auto value=ticketProductivity(devices,width);value.insert("observed",observedProductivity_.observe(devices,width,productivityClock_.nsecsElapsed()));if(value==productivity_)return;productivity_=value;setProperty("pgn_ticket_productivity",value);update();}
    void presentNetworkTicketCounts(qint64 total,qint64 confirmed){
        if(total==networkTickets_&&confirmed==confirmedTickets_)return;
        networkTickets_=total;
        confirmedTickets_=confirmed;
        update();
    }
    void presentNetworkPower(std::optional<double> power,qint64 minersSoFar){
        if(power==networkPower_&&minersSoFar==minersSoFar_)return;
        networkPower_=power;minersSoFar_=minersSoFar;
        update();
    }
    void presentNetworkGoldState(const QJsonObject& state){
        const auto height=state.value("height").toInteger(-1);
        const auto gold=state.value("gold_blocks").toInteger(-1);
        if(height<0||gold<0||gold>height||state.value("genesis")!=coreGenesis_)return;
        if(state.contains("searching_miners")){searchingMiners_=state.value("searching_miners").toInteger(-1);searchingTickets_=state.value("searching_tickets").toInteger();searchingRead_.start();}
        networkGoldState_=state;
        update();
    }
protected:
    bool event(QEvent* event)override{if(event->type()==QEvent::ToolTip){auto* help=static_cast<QHelpEvent*>(event);if(trackedRect_.contains(help->pos())){QToolTip::showText(help->globalPos(),"Distinct ranges computed, still running or paused on this client, within the selected period.",this,trackedRect_.toRect());}else if(timingRect_.contains(help->pos())){QToolTip::showText(help->globalPos(),QString("Average compute time of %1 complete ranges measured from the start. Audits and waiting are excluded. Partial or interrupted clock measurements are excluded.").arg(scope().value("completed_timed_tickets").toVariant().toLongLong()),this,timingRect_.toRect());}else if(rosettesRect_.contains(help->pos())){QToolTip::showText(help->globalPos(),"Rosettes found in each range, against its ticket's original unrounded target. These counts do not mean audited, accepted or paid. A dash means older statistics did not retain that complete count.",this,rosettesRect_.toRect());}
        else if(powerRect_.contains(help->pos()))QToolTip::showText(help->globalPos(),"What the graphics cards at work compute: the ranges each miner started in an hour, divided by that time. It does not wait for a block. Audits are not counted.",this,powerRect_.toRect());
        else if(minersRect_.contains(help->pos()))QToolTip::showText(help->globalPos(),"Different miners who handed in at least one report since the first ticket of this chain.",this,minersRect_.toRect());
        else if(activeRect_.contains(help->pos()))QToolTip::showText(help->globalPos(),"Miners who hold a ticket now. The next ticket of a card is reserved while the present one is computed, so there may be more tickets than miners.",this,activeRect_.toRect());
        else QToolTip::hideText();event->accept();return true;}return QWidget::event(event);}
    void contextMenuEvent(QContextMenuEvent* event)override{
        QMenu menu(this);auto* detail=menu.addMenu("Ranges/h details");
        const auto observed=productivity_.value("observed").toObject();
        auto* caption=detail->addAction("Observed · includes confirmed waiting");caption->setEnabled(false);
        for(const auto& item:observed.value("devices").toArray()){
            const auto row=item.toObject();const auto value=row.value("tickets_per_hour");
            const auto seconds=row.value("wall_time_ns").toString().toDouble()/1e9;
            const auto text=value.isDouble()?QString("%1 · %2 ranges/h · %3s").arg(row.value("label").toString(),QString::number(value.toDouble(),'g',4),QString::number(seconds,'f',0)):QString("%1 · %2").arg(row.value("label").toString(),row.value("state").toString());
            detail->addAction(text)->setEnabled(false);
        }
        detail->addSeparator();detail->addAction("Calculation estimate · excludes waiting")->setEnabled(false);
        for(const auto& item:productivity_.value("devices").toArray()){
            const auto row=item.toObject();const auto value=row.value("tickets_per_hour");detail->addAction(QString("%1 · %2").arg(row.value("label").toString(),value.isDouble()?QString::number(value.toDouble(),'g',4)+" ranges/h":QString("—")))->setEnabled(false);
        }
        menu.addSeparator();auto* positions=menu.addAction("Copy exact positions");auto* tests=menu.addAction("Copy exact test count");auto* start=menu.addAction("Copy exact range start");auto* end=menu.addAction("Copy exact range end (exclusive)");const auto chosen=menu.exec(event->globalPos());if(chosen==positions)QGuiApplication::clipboard()->setText(scalar(scope(),"positions"));else if(chosen==tests)QGuiApplication::clipboard()->setText(scalar(scope(),"tests"));else if(chosen==start)QGuiApplication::clipboard()->setText(scalar(context_,"start"));else if(chosen==end)QGuiApplication::clipboard()->setText(scalar(context_,"end"));
    }
    void resizeEvent(QResizeEvent* event)override{QWidget::resizeEvent(event);const int gap=6,w=std::max(3,width()-16-2*gap),third=w/3;ticketButton_->setGeometry(8,2,third,24);sessionButton_->setGeometry(8+third+gap,2,third,24);historyButton_->setGeometry(8+2*(third+gap),2,w-2*third,24);scroll_->setGeometry(std::max(0,width()-10),31,9,std::max(1,height()-33));}
    void wheelEvent(QWheelEvent* event)override{
        if(scroll_->isVisible()&&event->angleDelta().y()){
            scroll_->setValue(scroll_->value()-event->angleDelta().y()/120*scroll_->singleStep());event->accept();return;
        }
        QWidget::wheelEvent(event);
    }
    void paintEvent(QPaintEvent* event)override{
        QPainter p(this);p.setRenderHint(QPainter::TextAntialiasing);
        // Only counters move: their lines alone are painted again.
        if(counts_.only(event->region())){p.setClipRect(rowsArea_);for(const auto& line:moving_)paintLine(p,line);return;}
        moving_.clear();counts_.clear();
        const QStringList labels{"Ranges computed","Local ranges","Integers","PRP tests","Active time","Avg search/range","Gold","Silver","Bronze","Rust","Largest gap"};
        const auto& data=scope();const auto v=values();
        const auto network=networkSummary();
        const auto coverage=networkBitCoverage(coreMetrics_,coreGenesis_,context_.value("bits").toInt(),coreReceived_.isValid()?coreReceived_.elapsed():90001);
        const bool hasCoverage=coreBound_&&network.value("available").toBool()&&coverage.value("available").toBool();
        setProperty("pgn_bit_range_coverage",hasCoverage?coverage:QJsonObject{{"available",false}});
        const bool networkAvailable=network.value("available").toBool();
        const auto sourceGenesis=context_.value("genesis").toString();
        const bool networkDelayed=coreBound_&&coreDelayed_&&!verifiedRows_.isEmpty()&&
            (sourceGenesis.isEmpty()||sourceGenesis==coreGenesis_);
        auto rows=networkDelayed?verifiedRows_:network.value("rows").toArray();
        setProperty("pgn_network_summary_available",networkAvailable);
        setProperty("pgn_network_summary_delayed",networkDelayed);
        setProperty("pgn_network_summary",network);
        constexpr double top=32.,domainHeight=22.,rateHeight=22.;
        const bool hasGoldReading=!networkGoldState_.isEmpty();
        const int networkLines=(rows.isEmpty()?6:int(rows.size()))+(networkDelayed?1:0)+(networkTickets_>=0?2:0)+(hasGoldReading?1:0);
        const bool footer=height()>=560;
        // The rows close up by a pixel or two before a scroll bar appears for a few pixels (Alex, 25 Dec 2026).
        const auto below=[&](double line){return top+domainHeight+rateHeight+8.+line*(1+networkLines)+(hasCoverage?10.+3.*line:0.)+(footer?34.:0.);};
        const double line=std::clamp(std::floor((height()-below(0)-11*17.)/(1+networkLines+(hasCoverage?3:0))),16.,18.);
        const double unit=std::clamp((height()-below(line))/11.,16.,25.);
        const double contentHeight=below(line)+11*unit;
        const bool needsScroll=contentHeight>height();
        {QSignalBlocker blocked(scroll_);scroll_->setRange(0,std::max(0,int(std::ceil(contentHeight-height()))));scroll_->setPageStep(std::max(1,height()-int(top)));}
        scroll_->setVisible(needsScroll);
        const double offset=scroll_->value(),left=8.,usable=std::max(1,width()-16-(needsScroll?12:0));
        const QRectF viewport(0,top,width()-(needsScroll?12:0),std::max(0,height()-int(top)));
        p.setClipRect(viewport);p.translate(0,-offset);rowsArea_=viewport;
        // Live values can move a splitter by a pixel. Crossing a width threshold
        // must not toggle the entire summary between two font sizes.
        QFont font("Consolas");font.setPixelSize(13);QFont detail=font;detail.setPixelSize(12);
        setProperty("pgn_summary_font_px",font.pixelSize());setProperty("pgn_summary_detail_font_px",detail.pixelSize());setProperty("pgn_summary_scrollable",needsScroll);
        QJsonArray regions;double y=top;
        auto region=[&](const QString& label,const QString& text,const QRectF& rect,int pixels){const auto visible=rect.translated(0,-offset).intersected(viewport);regions.append(QJsonObject{{"label",label},{"text",text},{"x",rect.x()},{"y",rect.y()-offset},{"width",rect.width()},{"height",rect.height()},{"font_px",pixels},{"visible",!visible.isEmpty()}});};
        auto row=[&](const QString& label,const QString& value,double height,const QColor& valueColor=QColor("#e7fff7")){
            Line text{{},label,value,{left,y,usable,height},valueColor,font};
            bool number=false;const auto amount=value.section(' ',0,0).toLongLong(&number);
            if(number&&counted(label)){
                // A smaller count of this computer is another ticket, not an event.
                text.key=label;counts_.read(text.key,value,double(amount),amount>counts_.bar(text.key)||label.contains("iners"));
                if(counts_.gesture(text.key)){
                    auto still=text;still.rect.translate(0,-offset);moving_.append(still);
                    counts_.place(text.key,still.rect.adjusted(-5,0,5,0).toAlignedRect()&viewport.toAlignedRect());
                }
            }
            const QRectF rect=text.rect;paintLine(p,text);
            region(label,value,rect,font.pixelSize());y+=height;
        };
        for(int i=0;i<labels.size();++i){
            const QRectF firstLine(left,y,usable,unit);
            if(i==1)trackedRect_=firstLine.translated(0,-offset).intersected(viewport);
            if(i==5)timingRect_=firstLine.translated(0,-offset).intersected(viewport);
            if(i==6)rosettesRect_=firstLine.translated(0,-offset).intersected(viewport);
            else if(i>6&&i<=9)rosettesRect_=rosettesRect_.united(firstLine.translated(0,-offset).intersected(viewport));
            row(labels[i],v.value(i),unit,QColor(i==6?"#ffd700":i==7?"#c0c0c0":i==8?"#cd7f32":i==9?"#ff6474":"#e7fff7"));

        }
        const int bits=context_.value("bits").toVariant().toInt(),minimum=context_.value("minimum_gap").toVariant().toInt();
        const QString bitText=bits?QString::number(bits):QString("—"),minText=minimum?QString::number(minimum):QString("—");
        const QString domain=width()>=190?QString("%1 bits · min gap ≥ %2").arg(bitText,minText):QString("%1b · min ≥ %2").arg(bitText,minText);
        p.setFont(font);p.setPen(QColor("#69efc5"));const QRectF domainRect(left,y,usable,domainHeight);p.drawText(domainRect,Qt::AlignVCenter,p.fontMetrics().elidedText(domain,Qt::ElideMiddle,int(usable)));region("Range",domain,domainRect,font.pixelSize());y+=domainHeight;
        setProperty("pgn_summary_range_regions",QJsonArray{QJsonObject{{"text",domain},{"y",domainRect.y()-offset},{"height",domainRect.height()},{"font_px",font.pixelSize()}}});
        const auto observed=productivity_.value("observed").toObject().value("total_tickets_per_hour");
        const auto total=observed.isDouble()?observed:productivity_.value("total_tickets_per_hour");const QString rate=total.isDouble()?(observed.isDouble()?QString{}:QString("≈ "))+QString::number(total.toDouble(),'g',3):QString("—");
        const double rateY=y;row("Ranges/h",rate,rateHeight);setProperty("pgn_productivity_regions",QJsonArray{QJsonObject{{"label","Ranges/h"},{"value",rate},{"y",rateY-offset},{"height",rateHeight}}});
        p.setPen(QColor("#2b5961"));p.drawLine(QPointF(left,y+3),QPointF(left+usable,y+3));y+=8;
        p.setFont(font);p.setPen(QColor(networkDelayed?"#edc17c":"#69efc5"));
        const auto seconds=network.value("window_seconds").toInteger();
        // The miners at work are counted now; the minutes only concern the reports.
        const bool searchingNow=searchingMiners_>=0&&searchingRead_.isValid()&&searchingRead_.elapsed()<120000&&rows.size()>1&&rows[1].toObject().value("label")=="Reporting miners";
        const QString networkTitle=networkDelayed?QString("Network · last verified"):
            !networkAvailable?QString("Network · unavailable"):searchingNow?QString("Network · now"):seconds<3600?QString("Network · last %1 min").arg(std::max<qint64>(1,(seconds+30)/60)):QString("Network · last %1 h %2 min").arg(seconds/3600).arg(seconds%3600/60);
        p.drawText(QRectF(left,y,usable,line),Qt::AlignVCenter,p.fontMetrics().elidedText(networkTitle,Qt::ElideRight,int(usable)));region("Network",networkTitle,QRectF(left,y,usable,line),font.pixelSize());y+=line;
        if(networkDelayed)row("UTC",verifiedUtc_,line,QColor("#edc17c"));
        QJsonArray networkRegions;powerRect_=minersRect_=activeRect_={};
        if(rows.isEmpty())for(const auto* label:{"All-time miners","Reporting miners","Network power","Gold merit","Reports pending","Audits available"})rows.append(QJsonObject{{"label",label},{"value","—"}});
        qint64 active=rows.size()>1?rows[1].toObject().value("value").toString().toLongLong():0;
        // The gateway only counts the miners who handed a ticket back in its last minutes, and starts again from nothing
        // with it: a miner who holds a ticket is active too.
        if(searchingNow){
            const auto miners=active=std::max(searchingMiners_,active);
            // More grey rows than miners: said here, so the two tabs never seem to disagree (Alex, 22 Dec 2026).
            rows[1]=QJsonObject{{"label","Active miners"},{"value",searchingTickets_>miners?QString("%1 · %2 tickets").arg(miners).arg(searchingTickets_):QString::number(miners)}};}
        // The list of tickets has its own clock: these two hold while the Core's figures wait for a block.
        for(auto&& item:rows){auto entry=item.toObject();const auto label=entry.value("label").toString();
            if(label=="Network power")entry.insert("value",networkPowerText(networkPower_));
            // Never fewer miners since the beginning than now.
            // A block's metrics carry the difficulty that block had to reach. A range that starts now gets the next one.
            else if(label=="Gold merit"&&hasGoldReading&&!coreDelayed_&&networkTipKnown_&&networkGoldState_.value("bestblockhash")==networkTipHash_
                    &&networkGoldState_.value("merit_target_q16").toInteger(-1)>0)entry.insert("value",meritTargetText(networkGoldState_.value("merit_target_q16").toInteger()));
            else if(label=="All-time miners"&&minersSoFar_>=0)entry.insert("value",QString::number(std::max({minersSoFar_,active,qint64(0)})));
            else continue;
            item=entry;}
        if(networkTickets_>=0){
            rows.prepend(QJsonObject{{"label","Confirmed tickets"},{"value",confirmedTickets_>=0?QString::number(confirmedTickets_):QString("—")}});
            rows.prepend(QJsonObject{{"label","Network tickets"},{"value",QString::number(networkTickets_)}});
        }
        if(hasGoldReading){
            const bool current=networkTipKnown_&&networkGoldState_.value("bestblockhash")==networkTipHash_&&
                networkGoldState_.value("height").toInteger(-1)==networkTipHeight_;
            rows.prepend(QJsonObject{{"label","Gold blocks"},{"value",current?
                QString::number(networkGoldState_.value("gold_blocks").toInteger()):QString("—")}});
        }
        for(const auto& item:rows){const auto object=item.toObject();const QString label=object.value("label").toString(),text=object.value("value").toString();const double at=y;row(label,text,line);
            for(auto [name,rect]:{std::pair{"Network power",&powerRect_},std::pair{"All-time miners",&minersRect_},std::pair{"Active miners",&activeRect_}})if(label==name)*rect=QRectF(left,at,usable,line).translated(0,-offset).intersected(viewport);
            networkRegions.append(QJsonObject{{"label",label},{"value",text},{"y",at-offset},{"height",line},{"font_px",font.pixelSize()}});}
        QJsonArray coverageRegions;
        if(hasCoverage){
            y+=6;
            for(const auto& item:QList<QPair<QString,QString>>{{QString("Reported · %1b").arg(coverage.value("bits").toInt()),"reported_ppb"},{"Audited","audited_ppb"},{"Before search start","excluded_ppb"}}){
                const auto quantity=item.second=="excluded_ppb"?"excluded_prefix":item.second=="audited_ppb"?"audited_positions":"reported_positions";
                const double at=y;const auto text=coveragePercent(coverage.value(item.second).toInteger(),coverage.value(quantity).toString()!="0");
                row(item.first,text,line,item.second=="excluded_ppb"?QColor("#91b9b5"):QColor("#69efc5"));
                coverageRegions.append(QJsonObject{{"label",item.first},{"value",text},{"y",at-offset},{"height",line},{"font_px",font.pixelSize()}});
            }
            y+=4;
        }
        setProperty("pgn_bit_range_coverage_regions",coverageRegions);
        setProperty("pgn_network_summary_regions",networkRegions);setProperty("pgn_summary_layout_regions",regions);
        counts_.settle();
        if(footer){p.setFont(detail);p.setPen(QColor("#79a8a5"));p.drawText(QRectF(left,y+4,usable,30),Qt::AlignLeft|Qt::TextWordWrap,"Gold discoveries await audits; accepted blocks are separate.");}
    }
};
}
