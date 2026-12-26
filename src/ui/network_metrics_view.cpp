#include "ui/render/chart_chip.h"
#include "ui/render/time_zone_switch.h"
#include "ui/network_metrics_view.h"
#include "ui/loading_outline.h"
#include "ui/legend_switches.h"
#include "ui/refresh_button.h"
#include "ui/network_metrics_caption.h"
#include "ui/rational_formats.h"
#include "ui/network_series_chart.h"
#include "wallet/network_metrics_snapshot.h"
#include <QDateTime>
#include <QEvent>
#include <QJsonArray>
#include <QButtonGroup>
#include <QFontMetricsF>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QVBoxLayout>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <optional>
#include <algorithm>
#include <cmath>
#include <limits>

namespace pgn::ui {
NetworkMetricsHub::NetworkMetricsHub(Reader reader,QObject* parent):QObject(parent),reader_(std::move(reader)){
    timer_.setInterval(5000);
    connect(&timer_,&QTimer::timeout,this,[this]{
        const bool visible=std::any_of(subscribers_.begin(),subscribers_.end(),[](const auto& item){return item.owner&&item.owner->isVisible();});
        if(visible||snapshot_.isEmpty())refresh();
    });
    timer_.start();
}
void NetworkMetricsHub::subscribe(QWidget* owner,std::function<void(const QJsonObject&,const QString&)> receive){
    subscribers_.push_back({owner,std::move(receive)});
    if(owner)owner->installEventFilter(this);
    if(!snapshot_.isEmpty()||!error_.isEmpty())subscribers_.back().receive(snapshot_,error_);
}
bool NetworkMetricsHub::eventFilter(QObject* watched,QEvent* event){
    if(event->type()==QEvent::Show){
        const QPointer<QWidget> page=qobject_cast<QWidget*>(watched);
        // Show arrives before normal child visibility is settled. One queued
        // shared refresh covers Mining as well as either graph, without a
        // second request for sibling shows or rapid tab switches.
        QTimer::singleShot(0,this,[this,page]{
            if(page&&page->isVisible()&&!busy_&&(!lastDispatch_.isValid()||lastDispatch_.elapsed()>=5000))refresh();
        });
    }
    return QObject::eventFilter(watched,event);
}
void NetworkMetricsHub::setSpan(int seconds){
    if(seconds!=86400&&seconds!=604800&&!(seconds==3600&&finestSpan_<=3600))return;
    if(span_==seconds)return;span_=seconds;refresh();
}
void NetworkMetricsHub::observeTip(const QString& genesis,const QString& hash,qint64 height){
    if(genesis==genesis_&&hash==tipHash_&&height==tipHeight_)return;
    const bool changedBranch=(!genesis_.isEmpty()&&genesis!=genesis_)||height<tipHeight_||
        (height==tipHeight_&&hash!=tipHash_)||
        (height==snapshot_.value("height").toInteger(-1)&&QJsonValue(hash)!=snapshot_.value("bestblockhash"));
    genesis_=genesis;tipHash_=hash;tipHeight_=height;
    if(changedBranch){
        ++branchGeneration_;
        snapshot_={};
        error_="Network branch changed · refreshing verified metrics";
        setProperty("pgn_network_metrics_error",error_);
        notifySubscribers();
    }
    refresh();
}
void NetworkMetricsHub::refresh(){
    if(busy_){pending_=true;return;}
    lastDispatch_.start();busy_=true;const auto span=span_;const auto generation=branchGeneration_;
    const QPointer<NetworkMetricsHub> guard(this);
    // Alex, 10 Dec 2026: a chain younger than a day looks the same in 24 h, 7 d and All. Ask the shortest period
    // that still holds the whole chain, so the three show the same points, scales and averages.
    int asked=span;
    if(chainSeconds_>=0)for(const int shorter:{finestSpan_,86400,604800})if(shorter<asked&&shorter>chainSeconds_+60){asked=shorter;break;}
    reader_(asked,[guard,span,generation](QJsonObject snapshot,QString error){
        if(!guard)return;guard->busy_=false;
        if(span!=guard->span_||generation!=guard->branchGeneration_){
            guard->pending_=false;guard->refresh();return;
        }
        if(error.isEmpty()){
            // A snapshot that starts at block 1 holds the whole chain: its age is known.
            const auto points=snapshot.value("points").toArray();
            if(!points.isEmpty()&&points.first().toObject().value("height").toInteger(-1)<=1)
                guard->chainSeconds_=snapshot.value("median_time_past").toInteger()-points.first().toObject().value("time").toInteger();
            else guard->chainSeconds_=-1;
            guard->snapshot_=std::move(snapshot);
        }
        const bool changed=guard->error_!=error;guard->error_=error;
        if(changed)guard->setProperty("pgn_network_metrics_error",error);
        guard->notifySubscribers();
        if(!guard)return;
        if(guard->pending_){guard->pending_=false;guard->refresh();}
    });
}
void NetworkMetricsHub::observeGatewaySearch(const QString& hash,const QJsonObject& sample){
    if(hash!=snapshot_.value("bestblockhash").toString())return;
    gatewaySearchTip_=hash;
    gatewaySearch_=sample;
    gatewaySearchAge_.start();
    notifySubscribers();
}
void NetworkMetricsHub::notifySubscribers(){
    std::erase_if(subscribers_,[](const auto& item){return item.owner.isNull();});
    const auto subscribers=subscribers_;
    auto snapshot=snapshot_;
    if(!gatewaySearch_.isEmpty()&&gatewaySearchTip_==snapshot.value("bestblockhash").toString()
       &&gatewaySearchAge_.isValid()&&gatewaySearchAge_.elapsed()<45000)
        snapshot.insert("gateway_recent_search",gatewaySearch_);
    addPower(snapshot);
    const auto error=error_;
    for(const auto& item:subscribers)if(item.owner)item.receive(snapshot,error);
}
void NetworkMetricsHub::addPower(QJsonObject& snapshot){
    const auto points=snapshot.value("points").toArray();
    if(!readPower||points.isEmpty())return;
    // As many readings as the Core gives points, at round times: the curve does not move when the clock does.
    const auto now=QDateTime::currentSecsSinceEpoch(),first=std::min(now,points.first().toObject().value("time").toInteger());
    const auto step=std::max<qint64>(1,(now-first+254)/255);
    const auto put=[&snapshot,this]{
        snapshot.insert("power",power_.readings);
        snapshot.insert("power_now",power_.readings.last().toObject().value("rate"));
    };
    const auto revision=powerRevision?powerRevision():quint64{};
    const auto round=now/std::min<qint64>(60,step);
    if(powerRevision&&!power_.readings.isEmpty()&&power_.revision==revision&&power_.round==round&&power_.points==points)return put();
    std::vector<qint64> times;
    for(auto at=(first+step-1)/step*step;at<now;at+=step)times.push_back(at);
    times.push_back(now);
    const auto power=readPower(times);
    QJsonArray readings;
    for(std::size_t i=0;i<times.size()&&i<power.size();++i)
        readings.append(QJsonObject{{"time",times[i]},{"seconds",step},{"rate",power[i]?QJsonValue(*power[i]):QJsonValue(QJsonValue::Null)}});
    power_={points,readings,revision,round};
    put();
}
void NetworkMetricsHub::setFinestSpan(int seconds){
    if(seconds==3600||seconds==86400)finestSpan_=seconds;
}
void NetworkMetricsHub::setBlockDifficulty(std::shared_ptr<const pgn::wallet::DifficultySeries> series){
    if(series==blockDifficulty_)return;
    blockDifficulty_=std::move(series);
    notifySubscribers();
}
void NetworkMetricsHub::observeDifficultyArchive(const QString& file,const pgn::wallet::DifficultySummary& summary){
    if(!summary.available)return;
    if(!archiveReader_){
        archiveReader_=new QFutureWatcher<pgn::wallet::DifficultySeries>(this);
        connect(archiveReader_,&QFutureWatcher<pgn::wallet::DifficultySeries>::finished,this,[this]{
            auto series=archiveReader_->result();
            // Keep what is on screen when a read fails; the next tip tries again.
            if(series.complete)setBlockDifficulty(std::make_shared<const pgn::wallet::DifficultySeries>(std::move(series)));
            if(archivePending_){
                const auto next=*archivePending_;archivePending_.reset();
                observeDifficultyArchive(next.first,next.second);
            }
        });
    }
    if(archiveReader_->isRunning()){archivePending_=std::pair{file,summary};return;}
    if(blockDifficulty_&&blockDifficulty_->genesis==summary.genesis&&blockDifficulty_->tipHash==summary.tipHash)return;
    // Off the interface thread; only the new blocks are read when the tip extends what is held.
    archiveReader_->setFuture(QtConcurrent::run([file,summary,previous=blockDifficulty_,cancel=archiveCancel_]{
        return pgn::wallet::readDifficultySeries(file,summary,cancel,previous.get());
    }));
}
NetworkMetricsHub::~NetworkMetricsHub(){
    // Closing waits for one row of the archive at most, not for the whole chain.
    archiveCancel_->store(true);
    if(archiveReader_)archiveReader_->waitForFinished();
}
namespace {
class NetworkMetricsView final:public QWidget {
public:
    explicit NetworkMetricsView(NetworkMetricsHub* hub):hub_(hub){
        setObjectName("pgn-network-metrics-overview");
        setMinimumHeight(236);
        auto* layout=new QVBoxLayout(this);layout->setContentsMargins(0,0,0,0);layout->setSpacing(8);
        auto* row=row_=new QHBoxLayout;row->setSpacing(6);
        status_=new QLabel("Waiting for the node's first blocks…");status_->setWordWrap(true);
        status_->setStyleSheet(statusStyle(false));row->addWidget(status_,1);
        // Two lines at most, whatever the width: its bubble tells the rest, and the graph keeps its height.
        status_->ensurePolished();status_->setMaximumHeight(2*status_->fontMetrics().lineSpacing()+2);
        chart_=new NetworkSeriesChart(this);
        // One hour needs a 15 s step, which only a local node answers.
        std::vector<std::pair<QString,int>> periods{{"24 h",86400},{"7 d",604800}};
        if(hub_->finestSpan()<=3600)periods.insert(periods.begin(),std::pair<QString,int>{"1 h",3600});
        for(const auto& [label,seconds]:periods){
            auto* button=new ChartChip(label);
            button->setObjectName("pgn-network-metrics-span-"+QString::number(seconds));
            buttons_.push_back({seconds,button});
            connect(button,&QPushButton::clicked,this,[this,seconds=seconds]{choose(seconds,false);});
            row->addWidget(button);
        }
        whole_=new ChartChip("All");
        whole_->setObjectName("pgn-network-metrics-span-all");
        whole_->setToolTip("The chain from its first block. Difficulty is known for every block; the network power is read for the last 7 days.");
        connect(whole_,&QPushButton::clicked,this,[this]{choose(604800,true);});
        row->addWidget(whole_);
        row->addSpacing(8);

        // The legend is made of switches, like the table of tab 02 (Alex, 26 Dec 2026). The average is on from the start
        // (Alex, 10 Dec 2026: "j'aime beaucoup la moyenne… mets-la par défaut").
        auto* curves=curves_=new LegendSwitches("pgn-wallet-network-chart-",{},"Click to hide or show it on the graph",{
            {"power","Network power",NetworkSeriesChart::rateColor(),true,"What the graphics cards at work compute: the ranges each miner started in an hour, divided by that time."},
            {"smooth","1 h average",NetworkSeriesChart::smoothColor(),true,"Dashed line: the network power averaged over the hour before. "
                "The difficulty does not follow this line: it rises when Golds are found faster than one every 10 minutes and falls back, never below its floor, when they are slower."},
            {"difficulty","Difficulty",NetworkSeriesChart::meritColor()},
            {"blocks","Blocks",NetworkSeriesChart::railColor(),false}},true,this);
        curves->onToggle=[this,curves](const QString&){chart_->setHidden(curves->hidden());};
        chart_->setHidden({});
        legendAt_=row->count();
        row->addWidget(curves);

        utcSwitch_=new TimeZoneSwitch(this);
        chart_->setUtc(utcSwitch_->isChecked());
        connect(utcSwitch_,&QCheckBox::toggled,this,[this](bool utc){chart_->setUtc(utc);receive(snapshot_,error_,true);});
        row->addWidget(utcSwitch_);

        auto* reset=new ChartChip("Reset zoom",false);
        reset->setObjectName("pgn-wallet-network-chart-reset");
        reset->setToolTip("Scroll to zoom around the pointer. Drag to move. Double-click the graph to see the whole period again.");
        reset->setEnabled(false);
        connect(reset,&QPushButton::clicked,chart_,[this]{chart_->resetZoom();});
        chart_->zoomChanged=[reset](bool zoomed){reset->setEnabled(zoomed);};
        row->addWidget(reset);

        auto* again=new QPushButton("Refresh");
        again->setObjectName("pgn-wallet-network-chart-refresh");
        dressRefreshButton(again);
        again->setToolTip("Read the network power and the difficulty again now.");
        // The first reading, a period just chosen and the one asked for are told; the silent refresh is not.
        connect(again,&QPushButton::clicked,this,[this]{asked_=true;if(hub_)hub_->refresh();});
        new LoadingOutline(again,[this]{
            if(!hub_||!hub_->reading()){asked_=false;return QString{};}
            return asked_||!hub_->hasSnapshot()?QStringLiteral("Reading the graph\u2026"):QString{};
        });
        row->addWidget(again);

        layout->addLayout(row);
        below_=new QHBoxLayout;below_->addStretch(1);
        layout->addLayout(below_);
        layout->addWidget(chart_,1);
        syncPeriods();
        const QPointer<NetworkMetricsView> guard(this);
        hub_->subscribe(this,[guard](const QJsonObject& value,const QString& error){
            if(guard)guard->receive(value,error);
        });
        // A series read before this view existed is shown at once.
        chart_->setBlockDifficulty(hub_->blockDifficulty());
    }
    QSize minimumSizeHint()const override{
        const auto size=QWidget::minimumSizeHint();
        return{std::min(size.width(),std::max(tight()+120,curves_->width())),size.height()};
    }
protected:
    void resizeEvent(QResizeEvent* event)override{QWidget::resizeEvent(event);arrange();}
private:
    static QString statusStyle(bool problem){
        return problem?"color:#ffad4a;font:12px 'Segoe UI'":"color:#9fc4c4;font:12px 'Segoe UI'";
    }
    void choose(int seconds,bool wholeChain){
        asked_=true;
        wholeChain_=wholeChain;
        chart_->setWholeChain(wholeChain);
        chart_->resetZoom();
        hub_->setSpan(seconds);
        syncPeriods();
    }
    // The legend stands between the periods and the zone. In a narrow window it takes its own line under them, so that the
    // status keeps two lines at most.
    int tight()const{
        int out=0;
        for(int i=0;i<row_->count();++i){
            auto* item=row_->itemAt(i);
            if(item->widget()!=status_&&item->widget()!=curves_)out+=item->sizeHint().width()+row_->spacing();
        }
        return out;
    }
    void arrange(){
        const int words=status_->fontMetrics().horizontalAdvance(status_->text())*3/5;
        const bool inside=width()>=tight()+curves_->width()+row_->spacing()+words;
        if(inside==(below_->count()==1))return;
        if(inside){below_->removeWidget(curves_);row_->insertWidget(legendAt_,curves_);}
        else{row_->removeWidget(curves_);below_->insertWidget(0,curves_);}
        layout()->activate();
    }
    void syncPeriods(){
        // Another view of the same hub may have picked a shorter period.
        if(wholeChain_&&hub_->span()!=604800){wholeChain_=false;chart_->setWholeChain(false);}
        for(const auto& [seconds,button]:buttons_)button->setChecked(!wholeChain_&&seconds==hub_->span());
        whole_->setChecked(wholeChain_);
    }
    void receive(const QJsonObject& value,const QString& error,bool force=false){
        const bool changed=force||snapshot_!=value||error_!=error;
        if(snapshot_.value("points")!=value.value("points")
           ||snapshot_.value("span_seconds")!=value.value("span_seconds")
           ||snapshot_.value("window_seconds")!=value.value("window_seconds")
           ||snapshot_.value("power")!=value.value("power"))
            chart_->setSnapshot(value);
        chart_->setBlockDifficulty(hub_->blockDifficulty());
        snapshot_=value;error_=error;
        syncPeriods();
        const auto caption=networkMetricsCaption(value,error,QDateTime::currentDateTimeUtc(),chart_->utc(),chart_->tipTimeMs());
        auto tip=networkMetricsTechnicalTip(value);
        const auto recent=value.value("gateway_recent_search").toObject();
        const auto coverage=recent.value("coverage_seconds");
        if(error.isEmpty()&&recent.value("scope")=="gateway_signed_search_reports"
           &&recent.value("window_seconds")==600&&pgn::wallet::metricInteger(coverage,600)
           &&pgn::wallet::metricInteger(recent.value("reports"))
           &&pgn::wallet::metricPositions(recent.value("reported_positions"))){
            // Reports arrive in bursts: their count is a detail of the node, never a second power beside the first.
            tip+=coverage.toInteger()==600
                ?QString("\nReports this node received in the last 10 min: %1").arg(reportedRateText(recent.value("reported_positions").toString(),600))
                :QString("\nReports this node received: counting since %1 s").arg(coverage.toInteger());
        }
        if(status_->text()!=caption){status_->setText(caption);arrange();}
        if(status_->toolTip()!=tip)status_->setToolTip(tip);
        const auto style=statusStyle(!error.isEmpty());
        if(status_->styleSheet()!=style)status_->setStyleSheet(style);
        setProperty("pgn_network_metrics_snapshot",value);setProperty("pgn_network_metrics_error",error);
        if(changed)update();
    }
    NetworkSeriesChart* chart_{};
    NetworkMetricsHub* hub_;
    QHBoxLayout* row_{};QHBoxLayout* below_{};LegendSwitches* curves_{};int legendAt_{};
    QLabel* status_{};
    QPushButton* whole_{};
    QJsonObject snapshot_;
    QString error_;
    std::vector<std::pair<int,QPushButton*>> buttons_;
    bool wholeChain_{},asked_{};
    TimeZoneSwitch* utcSwitch_{};
};
}
QWidget* createNetworkMetricsView(NetworkMetricsHub* hub){return new NetworkMetricsView(hub);}
}
