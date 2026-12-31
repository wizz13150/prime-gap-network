#include "app/card_name.h"
#include "app/horizon_user_paths.h"
#include "ui/engine_tools_view.h"
#include "ui/loading_outline.h"
#include "ui/screen_motion.h"
#include "ui/empty_hint.h"
#include "ui/benchmark_cpu_page.h"
#include "ui/benchmark_overview.h"
#include "ui/benchmark_speed_chart.h"
#include "ui/memory_benchmark_view.h"
#include "ui/panel_style.h"
#include "ui/refresh_button.h"
#include "ui/render/chart_chip.h"
#include "ui/wallet_style.h"
#include "ui/position_formats.h"
#include "telemetry.h"
#include "horizon_coin_navigation.h"
#include <QVBoxLayout>
#include <QButtonGroup>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QHeaderView>
#include <QScrollArea>
#include <QTabWidget>
#include <QFileDialog>
#include <QFile>
#include <QSaveFile>
#include <QDir>
#include <QJsonDocument>
#include <QJsonArray>
#include <QCryptographicHash>
#include <QUuid>
#include <QTimer>
#include <optional>

namespace pgn::ui { namespace {
QString optionalText(const std::optional<double>& v){return v?QString::number(*v,'g',8):QStringLiteral("Unavailable");}
QTableWidget* table(QWidget* owner,const QStringList& columns){
 auto* t=new QTableWidget(0,columns.size(),owner);t->setHorizontalHeaderLabels(columns);
 t->setEditTriggers(QAbstractItemView::NoEditTriggers);t->setSelectionBehavior(QAbstractItemView::SelectRows);
 t->verticalHeader()->hide();t->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
 t->horizontalHeader()->setStretchLastSection(true);t->setAlternatingRowColors(true);return t;
}
void rowHeight(QTableWidget* t,int row,const QStringList& cells){int lines=1;for(const auto& text:cells)lines=std::max(lines,int(text.count('\n'))+1);const int height=std::max(30,lines*QFontMetrics(ChartTextFont(13)).lineSpacing()+16);if(t->rowHeight(row)!=height)t->setRowHeight(row,height);}
void row(QTableWidget* t,const QStringList& cells){int n=t->rowCount();t->insertRow(n);for(int i=0;i<cells.size();++i)t->setItem(n,i,new QTableWidgetItem(cells[i]));rowHeight(t,n,cells);}
void stableRows(QTableWidget* t,const QList<QStringList>& rows){
 t->setUpdatesEnabled(false);
 if(t->rowCount()!=rows.size())t->setRowCount(rows.size());
 for(int r=0;r<rows.size();++r)for(int c=0;c<rows[r].size();++c){
  auto* item=t->item(r,c);if(!item)t->setItem(r,c,new QTableWidgetItem(rows[r][c]));
  else if(item->text()!=rows[r][c])item->setText(rows[r][c]);
 }
 for(int r=0;r<rows.size();++r)rowHeight(t,r,rows[r]);
 t->setUpdatesEnabled(true);
}
QString jsonText(const QJsonValue& value){
 if(value.isNull()||value.isUndefined()||(value.isString()&&value.toString().trimmed().isEmpty()))return "Unavailable";
 return value.isString()?value.toString():QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact).mid(1).chopped(1);
}
QString positionText(const PositionFormats& value){return value.human=="—"?QString("Unavailable"):value.exact+"\n"+value.stackedText();}
QString profileText(const QString& key,const QJsonObject& profile){
 if(key!="start"&&key!="end")return jsonText(profile.value(key));
 const auto range=positionRangeFormats(profile.value("start").toString(),profile.value("end").toString());
 const auto value=range.valid?(key=="start"?range.start:range.end):positionFormats(profile.value(key).toString());
 return value.human=="—"?jsonText(profile.value(key)):positionText(value);
}
bool save(const QString& path,const QJsonObject& object,QString& error){
 QSaveFile file(path);if(!file.open(QIODevice::WriteOnly)){error=file.errorString();return false;}
 const auto bytes=QJsonDocument(object).toJson();if(file.write(bytes)!=bytes.size()||!file.commit()){error=file.errorString();return false;}return true;
}
QJsonObject readSmall(const QString& path,QString& error){
 QFile f(path);if(f.size()>65536){error="File exceeds64KiB bound";return {};}
 if(!f.open(QIODevice::ReadOnly)){error=f.errorString();return {};}
 QJsonParseError parse;const auto doc=QJsonDocument::fromJson(f.readAll(),&parse);
 if(parse.error!=QJsonParseError::NoError||!doc.isObject()){error="Invalid JSON object";return {};}return doc.object();
}
struct Sample {QString run,device,start,end,clock,engine,version,profile,artifact;quint64 ns{},positions{},tests{},retained{};QJsonObject raw;};
std::optional<Sample> counter(const FrontierTelemetrySnapshot& v){
 const auto age=v.observedUtc.msecsTo(QDateTime::currentDateTimeUtc());
 if(!v.authoritative||v.stale||!v.observedUtc.isValid()||age<0||age>5000||
   !v.raw.value("pgn_process_running").toBool()||v.raw.value("pgn_work_role")=="audit")return {};  // a speed is the speed of a search
 bool a=false,b=false,c=false,d=false;
 Sample s{v.runId,v.gpuUuid,v.domainStart,v.domainEnd,v.raw.value("pgn_clock_namespace").toString()};
 s.engine=v.engineId;s.version=v.engineVersion;s.profile=v.engineProfile;s.artifact=v.artifactSha256;
 s.ns=v.raw.value("pgn_source_time_ns").toString().toULongLong(&a);s.positions=v.rowsCompleted.toULongLong(&b);
 s.tests=v.raw.value("pgn_cumulative_tests").toString().toULongLong(&c);s.retained=v.cumulativeGapCandidates.toULongLong(&d);
 if(!a||!b||!c||!d||s.run.isEmpty()||s.device.isEmpty()||s.clock.isEmpty())return {};
 s.raw={{"run",s.run},{"gpu_uuid",s.device},{"start",s.start},{"end",s.end},{"clock_namespace",s.clock},
  {"engine",s.engine},{"version",s.version},{"profile",s.profile},{"engine_artifact_sha256",s.artifact},
  {"source_time_ns",QString::number(s.ns)},{"positions",QString::number(s.positions)},
  {"primality_tests",QString::number(s.tests)},{"retained_gaps",QString::number(s.retained)},
  {"observed_utc",v.observedUtc.toUTC().toString(Qt::ISODateWithMs)}};return s;
}
QJsonObject profile(const FrontierTelemetrySnapshot& v){return {{"engine",v.engineId},{"profile",v.engineProfile},
 {"version",v.engineVersion},{"gpu_uuid",v.gpuUuid},{"gpu_name",v.gpuName},{"start",v.domainStart},{"end",v.domainEnd},
 {"number_bits",v.numberBits?QJsonValue(*v.numberBits):QJsonValue()},{"engine_artifact_sha256",v.artifactSha256},
 {"source_observed_utc",v.observedUtc.toUTC().toString(Qt::ISODateWithMs)}};}
// The names a person reads, for the fields of a source.
QString fieldName(const QString& key){
 static const QHash<QString,QString> names{{"engine","Engine"},{"profile","Search"},{"version","Version"},{"gpu_uuid","Card identity"},{"gpu_name","Card"},
  {"start","Range start"},{"end","Range end"},{"number_bits","Size of the numbers (bits)"},{"engine_artifact_sha256","Engine file (SHA-256)"},{"source_observed_utc","Read (UTC)"}};
 return names.value(key,key);
}
// One line for each saved measurement; every digit is in the bubble of its cell.
void measurementRow(QTableWidget* t,const QJsonObject& r){
 const auto profile=r.value("profile").toObject();const auto at=QDateTime::fromString(r.value("observed_utc").toString(),Qt::ISODateWithMs);
 const auto positions=positionFormats(r.value("positions").toString());auto card=app::shortCardName(profile.value("gpu_name").toString());
 // A field the file does not have stays unavailable: never a speed of zero.
 const auto measured=[&](const char* key,auto text){return r.value(key).isDouble()?QString(text(r.value(key).toDouble())):QStringLiteral("Unavailable");};
 const QStringList cells{at.isValid()?localDateText(at.toSecsSinceEpoch()):QStringLiteral("Unavailable"),card.isEmpty()?QStringLiteral("Unavailable"):card,measured("positions_per_second",[](double v){return benchmarkSpeedText(v);}),measured("tests_per_second",[](double v){return benchmarkSpeedText(v,false)+" tests/s";}),
  positions.human=="—"?QStringLiteral("Unavailable"):positions.human,jsonText(r.value("retained_gaps")),measured("source_seconds",[](double v){return QString::number(v,'f',1)+" s";}),jsonText(profile.value("version"))};
 const QStringList exact{jsonText(r.value("observed_utc")),jsonText(profile.value("gpu_uuid")),jsonText(r.value("positions_per_second"))+" positions per second",jsonText(r.value("tests_per_second"))+" primality tests per second",
  positionText(positions),"Gaps the engine kept during the measurement",jsonText(r.value("source_seconds"))+" seconds, on the clock of the engine",jsonText(profile.value("engine_artifact_sha256"))};
 row(t,cells);for(int i=0;i<exact.size();++i)t->item(t->rowCount()-1,i)->setToolTip(plainTip(exact[i]));
}
constexpr auto NotMining="Mining is not running on this computer. Start it in tab 01, then come back to measure 30 seconds of it.";
class Tools final:public QWidget {
public:
 Tools(QString root,QWidget* parent):QWidget(parent),root_(std::move(root)){
  setObjectName("pgn-benchmark-workspace");setStyleSheet(dataPanelStyle()+WalletAccountStyle());
  auto* box=new QVBoxLayout(this);box->setContentsMargins(16,10,16,10);box->setSpacing(8);
  auto* title=new QLabel("BENCHMARK · THIS COMPUTER");title->setStyleSheet("font:700 18px 'Segoe UI';color:#e9fffb");box->addWidget(title);
  auto* notice=new QLabel("How fast your cards and your processor search. Mining goes on during a measurement, and nothing is sent to the network.");notice->setWordWrap(true);box->addWidget(notice);
  status_=new QLabel(NotMining,this);status_->setObjectName("pgn-tools-status");status_->setWordWrap(true);
  actions_=new QWidget(this);actions_->setSizePolicy(QSizePolicy::Preferred,QSizePolicy::Fixed);auto* actions=new QHBoxLayout(actions_);actions->setContentsMargins(0,0,0,0);
  seconds_=new screens::SecondsTrack(30,this);
  measure_=new QPushButton("Measure 30 seconds");measure_->setObjectName("pgn-benchmark-measure");measure_->setProperty("pgn_primary",true);measure_->setEnabled(false);measure_->setToolTip("Reads the counters of the running GPU for 30 seconds. Mining goes on.");actions->addWidget(measure_);
  cancel_=new QPushButton("Cancel");cancel_->setObjectName("pgn-benchmark-cancel");cancel_->setEnabled(false);cancel_->hide();actions->addWidget(cancel_);actions->addStretch();
  connect(measure_,&QPushButton::clicked,this,[this]{begin();});connect(cancel_,&QPushButton::clicked,this,[this]{finishError("Measurement cancelled. Mining is unchanged.");});
  auto* refresh=new QPushButton("Refresh");refresh->setObjectName("pgn-benchmark-refresh");dressRefreshButton(refresh);refresh->setToolTip("Read the measurements saved on this computer again");actions->addWidget(refresh);connect(refresh,&QPushButton::clicked,this,[this]{history();});new LoadingOutline(refresh,[]{return QString{};});  // read at once: the click alone is answered
  auto* exportButton=new QPushButton("Export…");exportButton->setObjectName("pgn-tools-export");actions->addWidget(exportButton);
  connect(exportButton,&QPushButton::clicked,this,[this]{exportSelected();});
  tabs_=new QTabWidget;tabs_->setObjectName("pgn-engine-tools-tabs");
  // CPU score first: the PGN Mark W1 benchmark of this processor (plan step 6); then the saved measurements in
  // plain words (study of 9 Dec 2026, section 1). Every earlier page stays, after them.
  {auto* cpuScroll=new QScrollArea;cpuScroll->setObjectName("pgn-benchmark-cpu-scroll");cpuScroll->setFrameShape(QFrame::NoFrame);cpuScroll->setWidgetResizable(true);cpuScroll->setStyleSheet("QScrollArea{background:transparent;border:0}");cpuScroll->viewport()->setAutoFillBackground(false);cpuScroll->setWidget(createBenchmarkCpuPage(root_,{},{},cpuScroll));tabs_->addTab(cpuScroll,"CPU score");}  // scrolls inside the tab: the Benchmark view keeps its small minimum height
  {overview_=table(this,{"Card","Engine","Measurements","Typical rate","Steadiness","Latest"});overview_->setObjectName("pgn-benchmark-overview");
   auto* page=new QWidget;auto* column=new QVBoxLayout(page);column->setContentsMargins(0,0,0,0);column->setSpacing(8);
   note_=new QFrame;note_->setObjectName("pgn-benchmark-note");note_->setStyleSheet("QFrame#pgn-benchmark-note{background:#07191f;border:1px solid #1d4a55;border-radius:8px}");auto* line=new QHBoxLayout(note_);line->setContentsMargins(20,12,20,12);line->setSpacing(22);
   mark_=new QLabel;mark_->setObjectName("pgn-benchmark-mark");line->addWidget(mark_);auto* words=new QVBoxLayout;words->setSpacing(3);line->addLayout(words,1);
   verdict_=new QLabel;verdict_->setObjectName("pgn-benchmark-verdict");verdict_->setTextFormat(Qt::PlainText);verdict_->setWordWrap(true);verdict_->setStyleSheet("font:600 16px 'Segoe UI';color:#e8fffb");words->addWidget(verdict_);
   compared_=new QLabel;compared_->setObjectName("pgn-benchmark-compared");compared_->setTextFormat(Qt::PlainText);compared_->setWordWrap(true);compared_->setStyleSheet("font:13px 'Segoe UI';color:#9fc4c4");words->addWidget(compared_);
   cards_=new BenchmarkCardBars;line->addWidget(cards_,1);
   note_->setToolTip("Horizon knows no measurement of cards elsewhere: this card is compared with its own earlier measurements, and with the other cards measured on this computer.");
   column->addWidget(note_);
   // Every measurement of one card, over time; a chip for each card of this computer.
   auto* chooser=new QHBoxLayout;chooser->setSpacing(6);auto* chooserTitle=new QLabel("YOUR MEASUREMENTS");chooserTitle->setStyleSheet("font:700 12px 'Segoe UI';color:#9fd8cf");chooser->addWidget(chooserTitle);chooser->addSpacing(8);
   chips_=new QHBoxLayout;chips_->setSpacing(6);chooser->addLayout(chips_);chooser->addStretch();column->addLayout(chooser);
   speeds_=new BenchmarkSpeedChart;column->addWidget(speeds_,3);column->addWidget(overview_,2);tabs_->addTab(page,"Overview");}
  source_=table(this,{"","What the running engine says"});source_->setObjectName("pgn-engine-source");tabs_->addTab(source_,"Source");
  hardware_=table(this,{"Card","Core MHz","Busy %","Memory busy %","Power W","Temperature °C","Read"});hardware_->setObjectName("pgn-benchmark-hardware");tabs_->addTab(hardware_,"Hardware");
  history_=table(this,{"Measured","Card","Speed","Primality tests","Positions searched","Gaps kept","Length","Engine"});history_->setObjectName("pgn-benchmark-history");tabs_->addTab(history_,"Measurements");
  memory_=createMemoryBenchmarkView(root_,this);tabs_->addTab(memory_,"Memory search");
  box->addWidget(HorizonCoinNavigation(tabs_,{{"00 CPU SCORE","YOUR PROCESSOR",TabIcon::Processor},{"01 OVERVIEW","YOUR CARDS",TabIcon::Benchmark},{"02 SOURCE","THE RUNNING ENGINE",TabIcon::Engine},{"03 HARDWARE","LIVE FROM THE DRIVER",TabIcon::Card},{"04 MEASUREMENTS","SAVED ON THIS PC",TabIcon::List},{"05 MEMORY SEARCH","BEST MEMORY SPEED",TabIcon::Memory}},this));history();
  new EmptyHint(source_,"The running GPU describes itself here: engine, version, range. It appears as soon as mining starts.");
  new EmptyHint(hardware_,"No graphics card is read yet. Its clocks, power and temperature appear here as soon as the driver answers.");
  new EmptyHint(history_,"No measurement yet. While mining runs, press Measure 30 seconds: its result stays here.");
  // The four buttons measure the running GPU: the two pages with a measure of their own do not show them.
  const auto own=[this]{const bool shown=tabs_->currentIndex()!=0&&tabs_->currentWidget()!=memory_;actions_->setVisible(shown);status_->setVisible(shown);seconds_->setVisible(shown);
   tabs_->setMinimumHeight(shown?240:0);};  // on a low window the list gives way, not the words of the buttons
  connect(tabs_,&QTabWidget::currentChanged,this,own);tabs_->setCurrentIndex(1);own();
  box->addWidget(tabs_,1);
  // Under the page they act on, so that the tabs never move from one page to the next.
  box->addWidget(status_);box->addWidget(seconds_);box->addWidget(actions_);
  timeout_=new QTimer(this);timeout_->setSingleShot(true);connect(timeout_,&QTimer::timeout,this,[this]{finishError("30 full seconds could not be measured: mining paused or stopped meanwhile. Nothing was saved.");});
 }
 void device(const FrontierTelemetrySnapshot& v){
  // Several cards may mine: the one being measured, else the first one found searching, keeps the page.
  if(v.gpuUuid!=(first_?first_->device:latest_.gpuUuid)&&(first_||counter(latest_)))return;
  if(memory_)presentMemoryBenchmarkSource(memory_,v);
  latest_=v;const auto p=profile(v);QList<QStringList> profileRows;for(const auto* key:{"gpu_name","gpu_uuid","engine","version","engine_artifact_sha256","profile","start","end","number_bits","source_observed_utc"})profileRows.append({fieldName(key),profileText(key,p)});stableRows(source_,profileRows);
  setProperty("pgn_engine_actual_run",v.runId);setProperty("pgn_engine_profile",p);
  const auto next=counter(v);if(!first_){measure_->setEnabled(bool(next));if(!property("pgn_benchmark_last_receipt").isValid()&&!property("pgn_benchmark_error").isValid())status_->setText(next?QString("The %1 is mining: a measurement takes 30 seconds and does not stop it.").arg(app::shortCardName(v.gpuName)):v.raw.value("pgn_process_running").toBool()&&v.raw.value("pgn_work_role")=="audit"?QString("The %1 is computing an audit. It can be measured as soon as it searches again.").arg(app::shortCardName(v.gpuName)):v.raw.value("pgn_process_running").toBool()?"Mining is running. Its counters are late: the measurement waits for them.":NotMining);return;}
  if(!next){
   // An audit between two ranges is not a stop: the measurement waits for the search that follows.
   if(v.raw.value("pgn_process_running").toBool()&&v.raw.value("pgn_work_role")=="audit"&&!v.stale){timeout_->start(45000);status_->setText(QString("The %1 is computing an audit. The 30 seconds start again with its next range.").arg(app::shortCardName(v.gpuName)));}
   return;
  }
  if(next->engine!=first_->engine||next->version!=first_->version||next->profile!=first_->profile||next->artifact!=first_->artifact){finishError("The identity of the engine changed during the measurement. Nothing was saved: measure again.");return;}
  // The card went on to its next range: 30 seconds of one range only, so they start again.
  if(next->run!=first_->run||next->start!=first_->start||next->end!=first_->end||next->clock!=first_->clock){first_=next;firstHardware_=hardwareSnapshot_;seconds_->begin();timeout_->start(45000);status_->setText(QString("The %1 started its next range: the 30 seconds start again.").arg(app::shortCardName(v.gpuName)));return;}
  if(next->ns<first_->ns){finishError("Source clock reset. No result saved.");return;}
  if(next->ns<=first_->ns)return;
  if(next->positions<first_->positions||next->tests<first_->tests||next->retained<first_->retained){finishError("Source counter reset. No result saved.");return;}
  const auto elapsed=next->ns-first_->ns;status_->setText(QString("Measuring the %1 · %2 of 30 seconds · mining goes on").arg(app::shortCardName(v.gpuName)).arg(double(elapsed)/1e9,0,'f',1));seconds_->reached(double(elapsed)/1e9);
  if(elapsed<30000000000ULL)return;
  const double seconds=double(elapsed)/1e9;const auto positions=next->positions-first_->positions,tests=next->tests-first_->tests,retained=next->retained-first_->retained;
  QJsonObject receipt{{"schema","pgn-source-window-benchmark-v1"},{"observed_utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
   {"profile",profile(v)},{"begin",first_->raw},{"end",next->raw},{"source_seconds",seconds},{"positions",QString::number(positions)},
   {"tests",QString::number(tests)},{"retained_gaps",QString::number(retained)},{"positions_per_second",double(positions)/seconds},{"tests_per_second",double(tests)/seconds},
   {"hardware_begin",firstHardware_},{"hardware_end",hardwareSnapshot_},{"scope","LOCAL_CURRENT_RUN_SOURCE_WINDOW"},{"controlled_comparison",false},{"network_published",false},{"cpu_mining",false}};
  const QString directory=pgn::app::mutableDataRoot(root_)+"/runtime/benchmarks";QString error;
  if(!QDir().mkpath(directory)||!save(directory+"/"+QUuid::createUuid().toString(QUuid::WithoutBraces)+".json",receipt,error)){finishError("Measurement was complete but could not be saved: "+error);return;}
  first_.reset();timeout_->stop();cancel_->setEnabled(false);cancel_->hide();measure_->setEnabled(true);setProperty("pgn_benchmark_last_receipt",receipt);status_->setText(QString("Saved: %1 over %2 seconds. Kept on this computer only.").arg(benchmarkSpeedText(double(positions)/seconds)).arg(seconds,0,'f',1));chosen_=v.gpuUuid;history(true);tabs_->setCurrentIndex(1);
 }
 void resources(const FrontierResourceTelemetrySnapshot& v){QJsonArray devices;QList<QStringList> hardwareRows;
  for(const auto& d:v.devices){hardwareRows.append({app::shortCardName(d.name),optionalText(d.smClockMhz),optionalText(d.utilizationPercent),optionalText(d.memoryUtilizationPercent),d.powerWatts?QString::number(*d.powerWatts,'f',0):optionalText(d.powerWatts),optionalText(d.temperatureC),localDateText(v.observedUtc.toSecsSinceEpoch(),true)});
   devices.append(QJsonObject{{"device",d.deviceId},{"name",d.name},{"sm_mhz",d.smClockMhz?QJsonValue(*d.smClockMhz):QJsonValue()},{"gpu_percent",d.utilizationPercent?QJsonValue(*d.utilizationPercent):QJsonValue()},{"memory_percent",d.memoryUtilizationPercent?QJsonValue(*d.memoryUtilizationPercent):QJsonValue()},{"temperature_c",d.temperatureC?QJsonValue(*d.temperatureC):QJsonValue()},{"power_watts",d.powerWatts?QJsonValue(*d.powerWatts):QJsonValue()},{"throttle_class",d.throttleClass}});}
  stableRows(hardware_,hardwareRows);hardwareSnapshot_={{"valid",v.valid},{"stale",v.stale},{"observed_utc",v.observedUtc.toUTC().toString(Qt::ISODateWithMs)},{"devices",devices}};
 }
private:
 // The chips follow the cards measured here; the one shown stays shown.
 void chooseCard(bool fresh){
  QStringList now;for(const auto& card:known_)now<<card.id+card.name;
  if(now!=chipsFor_){chipsFor_=now;
   while(auto* item=chips_->takeAt(0)){if(item->widget())item->widget()->deleteLater();delete item;}
   if(known_.size()>1)for(const auto& card:known_){auto* chip=new ChartChip(card.name);chip->setProperty("pgn_card",card.id);chips_->addWidget(chip);connect(chip,&QPushButton::clicked,this,[this,id=card.id]{chosen_=id;chooseCard(false);});}}
  const BenchmarkCard* shown=known_.isEmpty()?nullptr:&known_.first();for(const auto& card:known_)if(card.id==chosen_)shown=&card;
  speeds_->show(shown?*shown:BenchmarkCard{},fresh);
  for(int i=0;i<chips_->count();++i)if(auto* chip=qobject_cast<QPushButton*>(chips_->itemAt(i)->widget()))chip->setChecked(shown&&chip->property("pgn_card").toString()==shown->id);
 }
 void begin(){const auto s=counter(latest_);if(!s){status_->setText("Mining does not give its counters yet: the measurement did not start. Try again in a few seconds.");return;}setProperty("pgn_benchmark_error",QVariant());first_=s;firstHardware_=hardwareSnapshot_;seconds_->begin();measure_->setEnabled(false);cancel_->show();cancel_->setEnabled(true);timeout_->start(45000);status_->setText("Measuring for 30 seconds. The GPU keeps its current job.");}
 void finishError(const QString& error){first_.reset();timeout_->stop();seconds_->stop();cancel_->setEnabled(false);cancel_->hide();measure_->setEnabled(bool(counter(latest_)));status_->setText(error);setProperty("pgn_benchmark_error",error);}
 void history(bool fresh=false){history_->setRowCount(0);receipts_={};QDir directory(pgn::app::mutableDataRoot(root_)+"/runtime/benchmarks");const auto files=directory.entryInfoList({"*.json"},QDir::Files,QDir::Time);
  for(int n=0;n<std::min(int(files.size()),200);++n){QString error;const auto r=readSmall(files[n].absoluteFilePath(),error);if(r.value("schema")!="pgn-source-window-benchmark-v1")continue;receipts_.append(r);measurementRow(history_,r);}
  setProperty("pgn_benchmark_saved_count",receipts_.size());
  auto overview=pgn::ui::benchmarkOverview(receipts_);
  if(overview.isEmpty())overview.append({"No measurement saved yet","Press \"Measure 30 seconds\" while mining","0","","",""});
  const auto note=pgn::ui::benchmarkNote(receipts_);note_->setVisible(!note.card.isEmpty());mark_->setText(note.mark);mark_->setVisible(!note.mark.isEmpty());
  mark_->setStyleSheet(QString("font:700 44px 'Segoe UI';color:%1").arg(note.trend<0?"#ffbd69":"#69efc5"));verdict_->setText(app::shortCardName(note.card)+QString::fromUtf8(" \u00b7 ")+note.verdict);compared_->setText(note.details.join('\n'));
  known_=benchmarkCards(receipts_);cards_->show(known_);cards_->setVisible(known_.size()>1);chooseCard(fresh);
  stableRows(overview_,overview);overview_->setVisible(!known_.isEmpty());setProperty("pgn_benchmark_overview_rows",int(overview.size()));
 }
 void exportSelected(){const int selected=history_->currentRow();if(selected<0||selected>=receipts_.size()){status_->setText("Select a saved measurement to export.");return;}const auto object=receipts_[selected].toObject();
  const QString path=QFileDialog::getSaveFileName(this,"Export exact PGN source evidence",{},"JSON(*.json)");if(path.isEmpty())return;QString error;if(!save(path,object,error)){status_->setText("Export failed: "+error);return;}status_->setText("Export saved. Runtime and mining are unchanged.");
 }
 QString root_;QWidget* actions_{};QLabel *status_{},*mark_{},*verdict_{},*compared_{};QFrame* note_{};QTableWidget *overview_{},*source_{},*hardware_{},*history_{};QTabWidget* tabs_{};QWidget* memory_{};QPushButton *measure_{},*cancel_{};QTimer* timeout_{};screens::SecondsTrack* seconds_{};
 BenchmarkCardBars* cards_{};BenchmarkSpeedChart* speeds_{};QHBoxLayout* chips_{};QList<BenchmarkCard> known_;QStringList chipsFor_;QString chosen_;
 FrontierTelemetrySnapshot latest_;std::optional<Sample> first_;QJsonObject hardwareSnapshot_,firstHardware_;QJsonArray receipts_;
};
}
QWidget* createBenchmarkView(const QString& root,QWidget* p){return new Tools(root,p);}
void presentEngineTools(QWidget* w,const FrontierTelemetrySnapshot& v){if(auto* t=dynamic_cast<Tools*>(w))t->device(v);}
void presentBenchmarkResources(QWidget* w,const FrontierResourceTelemetrySnapshot& v){if(auto* t=dynamic_cast<Tools*>(w))t->resources(v);}
}
