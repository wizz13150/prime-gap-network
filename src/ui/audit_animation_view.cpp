#include "ui/audit_animation_view.h"
#include "ui/audit_activity_presentation.h"
#include "ui/fact_line.h"
#include "ui/legend_switches.h"
#include "ui/render/chart_chip.h"
#include "ui/render/pill_switch.h"
#include "ui/render/time_zone_switch.h"
#include <algorithm>
#include <cmath>
#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QLabel>
#include <QPointer>
#include <QPainter>
#include <QButtonGroup>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSet>
#include <QStandardPaths>
#include <QTimer>
#include <QVBoxLayout>
#include <QHBoxLayout>
#ifdef Q_OS_WIN
#include "ui/audit3d/audit_native_surface.h"
#elif defined(Q_OS_LINUX)
#include "ui/web/pages.h"
#endif
namespace pgn::ui{
namespace {
constexpr int auditPollMs=2000;
constexpr int backedOffPollMs=10000;
constexpr int slowReplyMs=350;
constexpr int fastReplyMs=150;
constexpr int fastRepliesBeforeStep=8;
}
void AuditAnimationView::registerLocalRenderer(){
#if defined(Q_OS_LINUX)
 pgn::web::loadPages();
#endif
}
struct AuditAnimationView::Impl{
 TicketSeriesReader series;
 // The tab opens on the graph (Alex, 16 Dec 2026: "le graphe par défaut"); the wallet's switch shows the animation.
 PillSwitch* animation{};QWidget* graphBar{};QLabel* title{};FactLine* graphInfo{};QButtonGroup* periods{};LegendSwitches* curves{};TimeZoneSwitch* zone{};
 bool graphShown()const{return animation&&!animation->isChecked();}
 void publishCurves(){
  if(curves)series.publish({{"action","curves"},{"hidden",QJsonArray::fromStringList(curves->hidden().values())}});
 }
 void showGraph(){
  series.publish({{"action","show"}});
  // No period lit after a zoom: the graph keeps its own window.
  if(periods&&periods->checkedId()>=0)series.publish({{"action","period"},{"seconds",periods->checkedId()}});
  publishCurves();
  series.publish({{"action","zone"},{"local",!(zone&&zone->isChecked())}});
  if(!records.isEmpty())series.publish({{"action","records"},{"records",records}});
  publishWork();
  series.open();
 }
 // The whole chain, one reading every five minutes. A range is 250e12 positions.
 Power power;std::function<qint64()> powerSince;
 void publishWork(){
  if(!power||!powerSince||!series.publish||!graphShown())return;
  const auto oldest=powerSince();if(oldest<=0)return;
  constexpr qint64 step=300;const auto end=QDateTime::currentSecsSinceEpoch()/step*step;
  std::vector<qint64> times;for(auto at=oldest/step*step;at<=end;at+=step)times.push_back(at);
  const auto read=power(times);QJsonArray points;
  for(std::size_t i=0;i<times.size()&&i<read.size();++i)
   points.append(QJsonArray{times[i],read[i]?QJsonValue(std::round(*read[i]*3600./250.e12*100.)/100.):QJsonValue(QJsonValue::Null)});
  series.publish({{"action","work"},{"points",points}});
 }
 QJsonArray records;
 // One line under the band (Alex, 20 Dec 2026): what the pointer reads on the graph at the left, its legend and buttons at
 // the right. The audit counts belong to the animation; tab 01 lists them too. An error shows unless the graph has been read:
 // a computer that cannot draw in 3D still has its graph (23 Dec 2026).
 void arrangeLine(const QWidget& view){
  const bool graph=graphShown()&&graphInfo&&!graphInfo->text().isEmpty()&&(graphRead||view.property("pgn_audit_animation_error").toString().isEmpty());
  title->setVisible(!graphShown());status->setVisible(!graph);if(graphInfo)graphInfo->setVisible(graph);
 }
 Reader reader;Projection projection;QTimer timer;QLabel* status{};QPushButton* previewButton{};qint64 height{};QString hash;QJsonArray watched,displayed;QJsonObject last;
 bool busy{},reset{true},started{},ready{},preview{},warming{},graphRead{};quint64 generation{};int fastReplies{};QTimer reprojectSoon;
#ifdef Q_OS_WIN
 pgn::audit3d::Surface* surface{};
#elif defined(Q_OS_LINUX)
 pgn::web::AuditSurface* surface{};
#endif
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
 QWidget* widget{};
#endif
};
AuditAnimationView::AuditAnimationView(Reader reader,Projection projection,QWidget* parent):QWidget(parent),impl_(std::make_unique<Impl>()){
 setObjectName("pgn-network-audit-animation");setMinimumHeight(220);impl_->reader=std::move(reader);impl_->projection=std::move(projection);
 auto* box=new QVBoxLayout(this);box->setContentsMargins(0,0,0,0);box->setSpacing(4);auto* band=new QFrame;band->setObjectName("pgn-audit-graph-line");band->setFixedHeight(36);
 band->setStyleSheet("QFrame#pgn-audit-graph-line{background:#0c2a2c;border:1px solid #2c6b66;border-radius:8px;}");
 auto* line=new QHBoxLayout(band);line->setContentsMargins(12,3,5,3);line->setSpacing(10);
 auto* title=impl_->title=new QLabel("NETWORK AUDITS");title->setStyleSheet("color:#bce3e7;font:600 11px 'Segoe UI';");line->addWidget(title);
 impl_->status=new QLabel(QStringLiteral("Connecting to current audit activity\u2026"));impl_->status->setStyleSheet("color:#93b8c4;font:11px 'Segoe UI';");impl_->status->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);line->addWidget(impl_->status,1);
 auto* previewButton=new QPushButton("Preview animation",this);impl_->previewButton=previewButton;previewButton->setEnabled(false);previewButton->setObjectName("pgn-preview-audit-animation");previewButton->hide();box->addWidget(band);
 connect(previewButton,&QPushButton::clicked,this,[this]{preview();});
#ifdef Q_OS_WIN
 impl_->widget=impl_->surface=new pgn::audit3d::Surface(this);
#elif defined(Q_OS_LINUX)
 impl_->surface=pgn::web::createAuditSurface(this);
 if(impl_->surface)impl_->widget=impl_->surface->widget();
#endif
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
 if(impl_->surface){
  box->addWidget(impl_->widget,1);
  impl_->surface->onPreview=[this]{preview();};
  impl_->surface->onAtlas=[this](const QJsonObject& command){
   if(command.value("action")=="graph_period"){
    // The graph lights the period it shows: none after a zoom or a pan, All after a double-click.
    if(auto* group=impl_->periods){
     const auto period=command.value("period");
     auto* lit=period.isDouble()?group->button(period.toInt()):nullptr;
     group->setExclusive(false);
     for(auto* button:group->buttons())button->setChecked(button==lit);
     group->setExclusive(true);
    }
    return;
   }
   if(command.value("action")=="graph_info"){
    // A miner's name is part of it: shown as text, never as markup.
    if(impl_->graphInfo){
     const auto said=command.value("text").toString().left(300);
     // A best merit named at the end of the line wears the colour the page was given for it (Alex, 22 Dec 2026).
     impl_->graphInfo->setFacts(said,said.contains(QStringLiteral(" \u00b7 Best merit "))?QColor(command.value("ink").toString()):QColor{});
     impl_->arrangeLine(*this);
    }
    return;
   }
   if(command.value("action")=="graph_winner"){
    if(impl_->graphShown()&&isVisible())
     impl_->series.winner(command.value("height").toInt(),command.value("tip").toString());
    return;
   }
   if(onAtlasCommand)onAtlasCommand(command);
   reproject();
  };
  impl_->surface->onWatched=[this](const QJsonArray& ids){if(!impl_->preview)impl_->displayed=ids;};
  impl_->surface->onReady=[this]{
   impl_->series.reset();
   if(impl_->animation){
    impl_->animation->setEnabled(true);
    if(impl_->graphShown())impl_->showGraph();
   }
   impl_->ready=true;impl_->previewButton->setEnabled(true);if(!isVisible()&&!impl_->warming)impl_->surface->suspend();refresh();};
  impl_->surface->onError=[this](const QString& said){
   // What a script of the page threw is no sentence for a reader; the property of the surface keeps it for a report.
   const QString error=said.startsWith("Uncaught")?QStringLiteral("The 3D animation cannot be shown on this computer"):said;
   impl_->previewButton->setEnabled(false);impl_->status->setText(error);setProperty("pgn_audit_animation_error",error);impl_->arrangeLine(*this);};
 }else
#endif
 {
  impl_->status->setText("The articulated audit renderer is currently available on Windows");previewButton->setEnabled(false);box->addStretch();
 }
 impl_->timer.setInterval(auditPollMs);connect(&impl_->timer,&QTimer::timeout,this,[this]{refresh();});impl_->timer.start();
 QTimer::singleShot(1200,this,[this]{prepareRenderer();});
 impl_->reprojectSoon.setSingleShot(true);impl_->reprojectSoon.setInterval(120);connect(&impl_->reprojectSoon,&QTimer::timeout,this,[this]{reproject();});
}
void AuditAnimationView::setRecordBlocks(const QJsonArray& records){
 if(impl_->records==records)return;impl_->records=records;
 if(impl_->graphShown()&&impl_->series.publish)impl_->series.publish({{"action","records"},{"records",records}});
}
void AuditAnimationView::setPowerReader(Power read,std::function<qint64()> oldest){impl_->power=std::move(read);impl_->powerSince=std::move(oldest);powerChanged();}
void AuditAnimationView::powerChanged(){if(isVisible())impl_->publishWork();}
void AuditAnimationView::keepTicketSeries(const QString& file,const QString& genesis){impl_->series.keepIn(file,genesis);}
void AuditAnimationView::observeTicketSeries(std::function<void(const QString&, const QJsonArray&)> receive)
{
 impl_->series.onCommitted=std::move(receive);
}
void AuditAnimationView::setTicketSeriesReader(TicketSeriesReader::Read read){
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
 if(!impl_->surface||impl_->animation||!read)return;
 impl_->series.read=std::move(read);
 impl_->series.publish=[this](QJsonObject message){
  const auto action=message.value("action");
  if(action=="loading")impl_->graphRead=false;
  else if(action=="cached"||action=="unavailable"||(action=="blocks"&&message.value("done").toBool()))impl_->graphRead=true;
  impl_->surface->project({{"__ticketGraph",message}});
 };
 auto& d=*impl_;
 auto* line=static_cast<QHBoxLayout*>(layout()->itemAt(0)->widget()->layout());
 d.graphInfo=new FactLine(this);d.graphInfo->setObjectName("pgn-audit-graph-info");
 d.graphInfo->setStyleSheet("color:#e8f4f2;font:13px 'Segoe UI';");line->addWidget(d.graphInfo,1);
 // The graph's legend, periods and time zone sit on the switch's line, with the wallet chart's own buttons
 // (Alex, 16 Dec 2026: "au même niveau que le bouton d'animation").
 d.graphBar=new QWidget(this);
 d.graphBar->setObjectName("pgn-audit-graph-bar");d.graphBar->setStyleSheet("#pgn-audit-graph-bar,#pgn-audit-graph-bar QLabel{background:transparent;}");
 auto* bar=new QHBoxLayout(d.graphBar);bar->setContentsMargins(0,0,0,0);bar->setSpacing(6);
 d.curves=new LegendSwitches("pgn-audit-graph-curve-",{},"Click to hide or show it on the graph",{
  {"computed","Tickets computed per hour",QColor("#5fd3a8")},{"average","Settled, 4 h average",QColor("#ffffff")},
  {"blocks","Blocks",QColor("#ffd700"),false}},true,d.graphBar);
 d.curves->onToggle=[this](const QString&){if(impl_->graphShown())impl_->publishCurves();};
 bar->addWidget(d.curves);bar->addSpacing(6);
 d.periods=new QButtonGroup(d.graphBar);d.periods->setExclusive(true);
 const std::pair<const char*,int> spans[]{{"1 h",3600},{"24 h",86400},{"7 d",604800},{"All",0}};
 for(const auto& [label,seconds]:spans){
  auto* chip=new ChartChip(QString::fromLatin1(label));
  chip->setObjectName("pgn-audit-graph-span-"+QString::number(seconds));
  chip->setChecked(seconds==604800);
  d.periods->addButton(chip,seconds);bar->addWidget(chip);
 }
 connect(d.periods,&QButtonGroup::idClicked,this,[this](int seconds){
  if(impl_->graphShown())impl_->series.publish({{"action","period"},{"seconds",seconds}});
 });
 d.zone=new TimeZoneSwitch(d.graphBar);bar->addWidget(d.zone);
 connect(d.zone,&QCheckBox::toggled,this,[this](bool utc){
  if(impl_->graphShown())impl_->series.publish({{"action","zone"},{"local",!utc}});
 });
 line->addWidget(d.graphBar);
 d.animation=new PillSwitch(this);
 d.animation->setObjectName("pgn-audit-mode-animation");d.animation->setText("Animation");
 d.animation->setAccessibleName("Animation instead of graph");
 d.animation->setToolTip("On: the live 3D animation of the audits. Off: the tickets computed and settled per hour.");
 d.animation->setEnabled(d.ready);
 line->addWidget(d.animation);d.arrangeLine(*this);
 connect(d.animation,&QCheckBox::toggled,this,[this](bool animate){
  auto& d=*impl_;
  d.graphBar->setVisible(!animate);d.arrangeLine(*this);
  d.series.stop();
  if(animate)d.series.publish({{"action","hide"}});else d.showGraph();
  d.preview=false;d.reset=true;
  if(!animate)d.series.observe(d.hash,int(d.height));
  else refresh();
 });
#else
 Q_UNUSED(read);
#endif
}
QString AuditAnimationView::loadingStep()const{
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
 if(!impl_->animation||!impl_->graphShown()||!property("pgn_audit_animation_error").toString().isEmpty())return {};
 if(!impl_->ready)return QStringLiteral("Opening the graph\u2026");
 return impl_->graphRead?QString{}:QStringLiteral("Reading the graph\u2026");
#else
 return {};
#endif
}
AuditAnimationView::~AuditAnimationView(){
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
 if(impl_->surface){
  impl_->surface->onReady={};impl_->surface->onPreview={};impl_->surface->onError={};impl_->surface->onWatched={};
  delete impl_->widget;impl_->widget=nullptr;impl_->surface=nullptr;
 }
#endif
}
void AuditAnimationView::prepareForStartup(std::function<void()> finished){
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
 if(!impl_->surface){if(finished)finished();return;}
 impl_->warming=true;impl_->widget->resize(std::max(1,window()->width()-36),260);impl_->surface->setPrewarming(true);prepareRenderer();refresh();
 auto* poll=new QTimer(this);poll->setInterval(25);auto elapsed=std::make_shared<QElapsedTimer>();elapsed->start();
 connect(poll,&QTimer::timeout,this,[this,poll,elapsed,finished=std::move(finished)]{
  // A hidden WebView may suspend animation frames. Startup needs decoded
  // assets and the queued verified view, not a paint of an invisible tab.
  const bool prepared=impl_->ready&&property("pgn_audit_initial_map_queued").toBool();
  if(!prepared&&impl_->widget->property("pgn_audit3d_error").toString().isEmpty()&&elapsed->elapsed()<8000)return;
  poll->stop();poll->deleteLater();impl_->warming=false;impl_->surface->setPrewarming(false);
  setProperty("pgn_audit_startup_prepared",prepared);setProperty("pgn_audit_startup_prepare_ms",elapsed->elapsed());
  if(!isVisible()){impl_->surface->suspend();impl_->reset=true;}if(finished)finished();
 });poll->start();
#else
 if(finished)finished();
#endif
}
void AuditAnimationView::prepareRenderer(){
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
 if(!impl_->surface||impl_->started)return;
 const QDir root(QCoreApplication::applicationDirPath());
 const auto assets=root.filePath("assets/audit-animation.rcc");
 const QFileInfo resource(assets);
 if(!resource.exists()&&!resource.isSymLink()){
  const auto error=QStringLiteral("The 3D animation assets are unavailable");
  impl_->status->setText(error);
  setProperty("pgn_audit_animation_error",error);
  return;
 }
#ifdef Q_OS_WIN
 const auto loader=root.filePath("WebView2Loader.dll");
 if(!QFileInfo::exists(loader)){
  const auto error=QStringLiteral("The local WebView2 loader is unavailable");
  impl_->status->setText(error);
  setProperty("pgn_audit_animation_error",error);
  return;
 }
#else
 const QString loader;
#endif
 impl_->started=true;
 setProperty("pgn_audit_animation_error",QString{});
 impl_->status->setText(QStringLiteral("Connecting to current audit activity\u2026"));
 impl_->surface->start(assets,QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)).filePath("audit3d-v1"),loader,"network-animation.html");
#endif
}
void AuditAnimationView::showEvent(QShowEvent* event){
 QWidget::showEvent(event);
 impl_->reset=true;
 impl_->preview=false;
 if(!impl_->last.isEmpty()){
  impl_->status->setText(QStringLiteral("Refreshing audit activity\u2026"));
  impl_->status->setToolTip({});
 }
 prepareRenderer();
 QTimer::singleShot(0,this,[this]{refresh();powerChanged();});
}
void AuditAnimationView::hideEvent(QHideEvent* event){impl_->series.stop();++impl_->generation;impl_->reset=true;impl_->preview=false;impl_->displayed={};
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
 if(impl_->surface)impl_->surface->suspend();
#endif
 QWidget::hideEvent(event);}
// A drag of the split resizes this view at each move. The page follows by itself; the map is projected again once the
// drag rests, not at each move (Alex, 22 Dec 2026: "ultra fluide").
void AuditAnimationView::resizeEvent(QResizeEvent* event){QWidget::resizeEvent(event);impl_->reprojectSoon.start();}
void AuditAnimationView::reproject(){
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
 if(impl_->ready&&(isVisible()||impl_->warming)&&impl_->projection){const auto projected=impl_->projection(auditAnimationRows(impl_->last),impl_->widget);impl_->surface->project(projected);if(!impl_->last.isEmpty()&&!projected.value("__atlas").toObject().isEmpty())setProperty("pgn_audit_initial_map_queued",true);}
#endif
}
void AuditAnimationView::preview(){
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
 if(!impl_->ready||impl_->graphShown())return;++impl_->generation;impl_->preview=true;impl_->status->setText(QStringLiteral("Animation preview \u00b7 simulated activity"));impl_->surface->preview(impl_->projection?impl_->projection({},impl_->widget):QJsonObject{});
 const auto generation=impl_->generation;QTimer::singleShot(35000,this,[this,generation]{if(generation!=impl_->generation||!isVisible())return;impl_->preview=false;impl_->reset=true;refresh();});
#endif
}
void AuditAnimationView::refresh(){
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
 if(!impl_->surface)return;
 if((isVisible()||impl_->warming)&&!impl_->started)prepareRenderer();
 if((!isVisible()&&!impl_->warming)||!impl_->ready||impl_->busy||impl_->preview||!impl_->reader)return;
 impl_->busy=true;const auto generation=impl_->generation;const bool reset=impl_->reset;const QPointer<AuditAnimationView> guard(this);
 QElapsedTimer responseTime;responseTime.start();
 impl_->reader(reset?0:impl_->height,reset?QString{}:impl_->hash,reset?QJsonArray{}:impl_->watched,[guard,generation,reset,responseTime](QJsonObject view,QString error){
  if(!guard)return;
  auto& d=*guard->impl_;
  d.busy=false;
  if((!guard->isVisible()&&!d.warming)||d.preview)return;
  if(generation!=d.generation){
   // A hide/show cannot start a fresh read while the previous one is busy.
   // Once it returns, refresh on the next event turn with the current generation.
   QTimer::singleShot(0,guard.data(),[guard]{if(guard)guard->refresh();});
   return;
  }
  const auto duration=responseTime.elapsed();
  const int interval=d.timer.interval();
  if(!error.isEmpty()||duration>=slowReplyMs){
   d.fastReplies=0;
   // Stagger overloaded clients so their retries do not land on the same tick.
   if(!d.warming&&interval<backedOffPollMs)
    d.timer.setInterval(backedOffPollMs+QRandomGenerator::global()->bounded(1500));
  }else if(duration>=fastReplyMs){
   d.fastReplies=0;
  }else if(interval>auditPollMs&&++d.fastReplies==fastRepliesBeforeStep){
   d.fastReplies=0;
   d.timer.setInterval(std::max(auditPollMs,interval-1000));
  }
  if(!error.isEmpty()){d.status->setText(d.last.isEmpty()?QStringLiteral("Waiting for the node\u2019s audit activity"):QStringLiteral("Last activity known \u00b7 the node answers late, trying again"));d.status->setToolTip(error);guard->setProperty("pgn_audit_animation_error",error);d.arrangeLine(*guard);return;}
  d.reset=false;d.last=view;const auto state=view.value("state").toObject();d.height=state.value("height").toInteger();d.hash=state.value("bestblockhash").toString();
  if(guard->onConfirmedActivity)guard->onConfirmedActivity(view);
  if(d.graphShown())d.series.observe(d.hash,int(d.height));
  const auto rows=auditAnimationRows(view);
  d.watched=d.displayed;QSet<QString> ids;for(const auto& id:d.displayed)ids.insert(id.toString());for(const auto& row:rows){const auto report=row.toObject();bool active=false;for(const auto& j:report.value("jobs").toArray()){const auto job=j.toObject();active|=job.value("state")=="committed"||(job.value("state")=="assigned"&&!job.value("expired").toBool());}if(active&&d.watched.size()<32&&!ids.contains(report.value("request_id").toString())){d.watched.append(report.value("request_id"));ids.insert(report.value("request_id").toString());}}
  const auto totals=view.value("totals").toObject();const auto jobs=totals.value("active_jobs").toInteger();d.status->setText(auditActivityHeadline(view));d.status->setToolTip(auditActivityExplanation(view));d.status->setWordWrap(true);
  guard->setProperty("pgn_audit_animation_global_jobs",jobs);guard->setProperty("pgn_audit_animation_height",d.height);guard->setProperty("pgn_audit_animation_error",QString{});d.arrangeLine(*guard);
  guard->setProperty("pgn_audit_animation_live_jobs",auditAnimationLiveJobs(view));
  const auto liveRows=view.value("live_audits").toObject().value("rows").toArray();
  guard->setProperty("pgn_audit_animation_live_reports",liveRows.size());
  const auto projected=d.projection?d.projection(rows,d.widget):QJsonObject{};d.surface->present({{"view",view},{"reset",reset},{"age_ms",0},{"projection",projected}});if(!projected.value("__atlas").toObject().isEmpty())guard->setProperty("pgn_audit_initial_map_queued",true);
 });
#endif
}
}
