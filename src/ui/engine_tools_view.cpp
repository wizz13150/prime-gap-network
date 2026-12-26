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
#include <QComboBox>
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
#include <QRegularExpression>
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
 const auto positions=positionFormats(r.value("positions").toString());auto card=profile.value("gpu_name").toString().simplified();card.remove("NVIDIA ").remove("GeForce ");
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
 Tools(QString root,bool bench,QWidget* parent):QWidget(parent),root_(std::move(root)),bench_(bench){
  setObjectName(bench?"pgn-benchmark-workspace":"pgn-engine-configuration-workspace");setStyleSheet(dataPanelStyle()+WalletAccountStyle());
  auto* box=new QVBoxLayout(this);box->setContentsMargins(16,10,16,10);box->setSpacing(8);
  auto* title=new QLabel(bench?"BENCHMARK · THIS COMPUTER":"ENGINE CONFIGURATION · CURRENT SOURCE");title->setStyleSheet("font:700 18px 'Segoe UI';color:#e9fffb");box->addWidget(title);
  auto* notice=new QLabel(bench?"How fast your cards and your processor search. Mining goes on during a measurement, and nothing is sent to the network.":
   "These settings identify the actual running source. Import/export is a local profile operation: it does not change CUDA, clocks, a reservation or a running job.");notice->setWordWrap(true);box->addWidget(notice);
  status_=new QLabel(bench?NotMining:"Waiting for the running engine",this);status_->setObjectName("pgn-tools-status");status_->setWordWrap(true);if(!bench)box->addWidget(status_);
  actions_=new QWidget(this);actions_->setSizePolicy(QSizePolicy::Preferred,QSizePolicy::Fixed);auto* actions=new QHBoxLayout(actions_);actions->setContentsMargins(0,0,0,0);if(!bench)box->addWidget(actions_);
  if(bench){
   seconds_=new screens::SecondsTrack(30,this);
   measure_=new QPushButton("Measure 30 seconds");measure_->setObjectName("pgn-benchmark-measure");measure_->setProperty("pgn_primary",true);measure_->setEnabled(false);measure_->setToolTip("Reads the counters of the running GPU for 30 seconds. Mining goes on.");actions->addWidget(measure_);
   cancel_=new QPushButton("Cancel");cancel_->setObjectName("pgn-benchmark-cancel");cancel_->setEnabled(false);cancel_->hide();actions->addWidget(cancel_);actions->addStretch();
   connect(measure_,&QPushButton::clicked,this,[this]{begin();});connect(cancel_,&QPushButton::clicked,this,[this]{finishError("Measurement cancelled. Mining is unchanged.");});
   auto* refresh=new QPushButton("Refresh");refresh->setObjectName("pgn-benchmark-refresh");dressRefreshButton(refresh);refresh->setToolTip("Read the measurements saved on this computer again");actions->addWidget(refresh);connect(refresh,&QPushButton::clicked,this,[this]{history();});new LoadingOutline(refresh,[]{return QString{};});  // read at once: the click alone is answered
  }else{
   auto* load=new QPushButton("Import profile…");load->setObjectName("pgn-engine-import");actions->addWidget(load);
   connect(load,&QPushButton::clicked,this,[this]{auto path=QFileDialog::getOpenFileName(this,"Import PGN source profile",{},"PGN profile(*.json)");if(!path.isEmpty())import(path);});
   auto* moduleLoad=new QPushButton("Inspect module capabilities…");moduleLoad->setObjectName("pgn-engine-module-import");actions->addWidget(moduleLoad);
   connect(moduleLoad,&QPushButton::clicked,this,[this]{const auto path=QFileDialog::getOpenFileName(this,"Inspect PGN module capabilities",{},"JSON(*.json)");if(path.isEmpty())return;QString error;const auto input=readSmall(path,error);if(!error.isEmpty())status_->setText("Module inspection rejected: "+error);else module(input,{},{});});
   auto* addModule=new QPushButton("Add module descriptor…");addModule->setObjectName("pgn-engine-module-add");actions->addWidget(addModule);
   connect(addModule,&QPushButton::clicked,this,[this]{const auto path=QFileDialog::getOpenFileName(this,"Add PGN engine module descriptor",{},"JSON(*.json)");if(!path.isEmpty())addModuleFile(path);});
  }
  auto* exportButton=new QPushButton(bench?"Export…":"Export current profile…");exportButton->setObjectName("pgn-tools-export");actions->addWidget(exportButton);
  connect(exportButton,&QPushButton::clicked,this,[this]{exportSelected();});
  tabs_=new QTabWidget;tabs_->setObjectName("pgn-engine-tools-tabs");
  // CPU score first: the PGN Mark W1 benchmark of this processor (plan step 6); then the saved measurements in
  // plain words (study of 9 Dec 2026, section 1). Every earlier page stays, after them.
  if(bench){auto* cpuScroll=new QScrollArea;cpuScroll->setObjectName("pgn-benchmark-cpu-scroll");cpuScroll->setFrameShape(QFrame::NoFrame);cpuScroll->setWidgetResizable(true);cpuScroll->setStyleSheet("QScrollArea{background:transparent;border:0}");cpuScroll->viewport()->setAutoFillBackground(false);cpuScroll->setWidget(createBenchmarkCpuPage(root_,{},{},cpuScroll));tabs_->addTab(cpuScroll,"CPU score");}  // scrolls inside the tab: the Benchmark view keeps its small minimum height
  if(bench){overview_=table(this,{"Card","Engine","Measurements","Typical rate","Steadiness","Latest"});overview_->setObjectName("pgn-benchmark-overview");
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
  if(bench){hardware_=table(this,{"Card","Core MHz","Busy %","Memory busy %","Power W","Temperature °C","Read"});hardware_->setObjectName("pgn-benchmark-hardware");tabs_->addTab(hardware_,"Hardware");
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
  }else{imported_=table(this,{"Property","Imported local profile"});imported_->setObjectName("pgn-engine-imported-profile");tabs_->addTab(imported_,"Imported profile");
   module_=table(this,{"Property","Module declaration / observation"});module_->setObjectName("pgn-engine-module-capabilities");tabs_->addTab(module_,"Module capabilities");
   stableRows(module_,{{"status","No module capabilities received"},{"applied","No application evidence received"}});
   auto* catalogue=new QHBoxLayout;moduleSelector_=new QComboBox;moduleSelector_->setObjectName("pgn-engine-module-selector");moduleSelector_->setMinimumContentsLength(18);catalogue->addWidget(moduleSelector_,1);
   auto* reload=new QPushButton("Reload module catalogue");reload->setObjectName("pgn-engine-module-reload");catalogue->addWidget(reload);
   new LoadingOutline(reload,[this]{return modulePending_.values().contains("module_list")?QStringLiteral("Reading the catalogue\u2026"):QString{};});
   auto* more=new QPushButton("Next page");more->setObjectName("pgn-engine-module-next-page");more->setEnabled(false);catalogue->addWidget(more);
   box->addLayout(catalogue);auto* moduleActions=new QHBoxLayout;
   auto* request=new QPushButton("Request for next job");request->setObjectName("pgn-engine-module-select");moduleActions->addWidget(request);
   auto* receipt=new QPushButton("Inspect last request");receipt->setObjectName("pgn-engine-module-receipt");receipt->setEnabled(false);moduleActions->addWidget(receipt);moduleActions->addStretch();box->addLayout(moduleActions);
   moduleStatus_=new QLabel("Module catalogue not loaded. Current source unchanged.");moduleStatus_->setObjectName("pgn-engine-module-status");moduleStatus_->setWordWrap(true);box->addWidget(moduleStatus_);
   connect(reload,&QPushButton::clicked,this,[this]{moduleCommand({{"action","module_list"}});});
   connect(more,&QPushButton::clicked,this,[this]{if(!moduleNextCursor_.isEmpty())moduleCommand({{"action","module_list"},{"after",moduleNextCursor_}});});
   connect(receipt,&QPushButton::clicked,this,[this]{if(!moduleLastSelection_.isEmpty())moduleCommand({{"action","module_receipt"},{"selection_id",moduleLastSelection_}});});
   connect(request,&QPushButton::clicked,this,[this]{
    if(moduleSelector_->currentData().toString().isEmpty()||latest_.runId.isEmpty()||latest_.gpuUuid.isEmpty()){moduleStatus_->setText("Choose a registered module and wait for the actual source epoch. No request sent.");return;}
    moduleCommand({{"action","module_select"},{"module_key",moduleSelector_->currentData().toString()},{"device_id",latest_.gpuUuid},
      {"owner","LOCAL_UI_OPERATOR"},{"expected_run",latest_.runId}});
   });
   box->addWidget(HorizonCoinNavigation(tabs_,{{"01 CURRENT","ACTUAL ENGINE"},{"02 IMPORTED","LOCAL PROFILE ONLY"},{"03 MODULE","DECLARED CAPABILITIES"}},this));}
  box->addWidget(tabs_,1);
  // Under the page they act on, so that the tabs never move from one page to the next.
  if(bench){box->addWidget(status_);box->addWidget(seconds_);box->addWidget(actions_);}
  timeout_=new QTimer(this);timeout_->setSingleShot(true);connect(timeout_,&QTimer::timeout,this,[this]{finishError("30 full seconds could not be measured: mining paused or stopped meanwhile. Nothing was saved.");});
 }
 void device(const FrontierTelemetrySnapshot& v){
  // Several cards may mine: the one being measured, else the first one found searching, keeps the page.
  if(v.gpuUuid!=(first_?first_->device:latest_.gpuUuid)&&(first_||counter(latest_)))return;
  if(memory_)presentMemoryBenchmarkSource(memory_,v);
  latest_=v;const auto p=profile(v);QList<QStringList> profileRows;for(const auto* key:{"gpu_name","gpu_uuid","engine","version","engine_artifact_sha256","profile","start","end","number_bits","source_observed_utc"})profileRows.append({fieldName(key),profileText(key,p)});stableRows(source_,profileRows);
  setProperty("pgn_engine_actual_run",v.runId);setProperty("pgn_engine_profile",p);
  const auto next=counter(v);if(!first_){if(bench_)measure_->setEnabled(bool(next));if(!property("pgn_benchmark_last_receipt").isValid()&&!property("pgn_benchmark_error").isValid())status_->setText(!bench_?(next?"The running engine answers":"Waiting for the running engine"):next?QString("The %1 is mining: a measurement takes 30 seconds and does not stop it.").arg(shortCard(v.gpuName)):v.raw.value("pgn_process_running").toBool()&&v.raw.value("pgn_work_role")=="audit"?QString("The %1 is computing an audit. It can be measured as soon as it searches again.").arg(shortCard(v.gpuName)):v.raw.value("pgn_process_running").toBool()?"Mining is running. Its counters are late: the measurement waits for them.":NotMining);return;}
  if(!next){
   // An audit between two ranges is not a stop: the measurement waits for the search that follows.
   if(v.raw.value("pgn_process_running").toBool()&&v.raw.value("pgn_work_role")=="audit"&&!v.stale){timeout_->start(45000);status_->setText(QString("The %1 is computing an audit. The 30 seconds start again with its next range.").arg(shortCard(v.gpuName)));}
   return;
  }
  if(next->engine!=first_->engine||next->version!=first_->version||next->profile!=first_->profile||next->artifact!=first_->artifact){finishError("The identity of the engine changed during the measurement. Nothing was saved: measure again.");return;}
  // The card went on to its next range: 30 seconds of one range only, so they start again.
  if(next->run!=first_->run||next->start!=first_->start||next->end!=first_->end||next->clock!=first_->clock){first_=next;firstHardware_=hardwareSnapshot_;seconds_->begin();timeout_->start(45000);status_->setText(QString("The %1 started its next range: the 30 seconds start again.").arg(shortCard(v.gpuName)));return;}
  if(next->ns<first_->ns){finishError("Source clock reset. No result saved.");return;}
  if(next->ns<=first_->ns)return;
  if(next->positions<first_->positions||next->tests<first_->tests||next->retained<first_->retained){finishError("Source counter reset. No result saved.");return;}
  const auto elapsed=next->ns-first_->ns;status_->setText(QString("Measuring the %1 · %2 of 30 seconds · mining goes on").arg(shortCard(v.gpuName)).arg(double(elapsed)/1e9,0,'f',1));seconds_->reached(double(elapsed)/1e9);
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
 void resources(const FrontierResourceTelemetrySnapshot& v){if(!bench_)return;QJsonArray devices;QList<QStringList> hardwareRows;
  for(const auto& d:v.devices){hardwareRows.append({shortCard(d.name),optionalText(d.smClockMhz),optionalText(d.utilizationPercent),optionalText(d.memoryUtilizationPercent),d.powerWatts?QString::number(*d.powerWatts,'f',0):optionalText(d.powerWatts),optionalText(d.temperatureC),localDateText(v.observedUtc.toSecsSinceEpoch(),true)});
   devices.append(QJsonObject{{"device",d.deviceId},{"name",d.name},{"sm_mhz",d.smClockMhz?QJsonValue(*d.smClockMhz):QJsonValue()},{"gpu_percent",d.utilizationPercent?QJsonValue(*d.utilizationPercent):QJsonValue()},{"memory_percent",d.memoryUtilizationPercent?QJsonValue(*d.memoryUtilizationPercent):QJsonValue()},{"temperature_c",d.temperatureC?QJsonValue(*d.temperatureC):QJsonValue()},{"power_watts",d.powerWatts?QJsonValue(*d.powerWatts):QJsonValue()},{"throttle_class",d.throttleClass}});}
  stableRows(hardware_,hardwareRows);hardwareSnapshot_={{"valid",v.valid},{"stale",v.stale},{"observed_utc",v.observedUtc.toUTC().toString(Qt::ISODateWithMs)},{"devices",devices}};
 }
 bool import(const QString& path){if(!imported_){status_->setText("Profile import is available in Engine Configuration only.");return false;}QString error;const auto input=readSmall(path,error);
  if(input.value("schema").toString()!="pgn-source-profile-v1"||!input.value("profile").isObject()){status_->setText("Profile import rejected: "+(error.isEmpty()?QString("Expected pgn-source-profile-v1"):error));return false;}
  // Whitelist data fields; imported executable paths, process identities and
  // Credentials can never become a runtime command or an applied setting.
  const auto source=input.value("profile").toObject();importedProfile_={};
  for(const auto* key:{"engine","profile","version","gpu_uuid","gpu_name","start","end","number_bits","engine_artifact_sha256","source_observed_utc"})if(source.contains(key))importedProfile_.insert(key,source.value(key));
  imported_->setRowCount(0);for(auto i=importedProfile_.begin();i!=importedProfile_.end();++i)row(imported_,{fieldName(i.key()),profileText(i.key(),importedProfile_)});
  setProperty("pgn_engine_imported_profile",importedProfile_);status_->setText("Local profile imported for comparison. Running engine and next reservation are unchanged.");tabs_->setCurrentWidget(imported_);return true;
 }
 bool module(const QJsonObject& input,const QString& observedUtc,const QString& artifact){
  if(!module_)return false;
  QString error;
  if(input.value("schema")!="pgn-engine-module-1")error="Expected pgn-engine-module-1";
  for(const auto* key:{"id","protocol"})if(!input.value(key).isString()||input.value(key).toString().trimmed().isEmpty())error=QString("Missing module %1").arg(key);
  for(const auto* key:{"host_refill","host_verification","whole_job_gpu_owned"})if(!input.value(key).isBool())error=QString("Expected boolean %1").arg(key);
  if(input.contains("single_low64_window")&&!input.value("single_low64_window").isBool())error="Expected boolean single_low64_window";
  if(input.contains("supported_high_word")){const auto value=input.value("supported_high_word");bool ok=false;const auto text=value.toString();text.toULongLong(&ok);const auto n=value.toDouble(-1);
   const bool stringValid=value.isString()&&ok&&QRegularExpression("^(0|[1-9][0-9]*)$").match(text).hasMatch();
   const bool numberValid=value.isDouble()&&n>=0&&n<=9007199254740991.&&n==double(quint64(n));
   if(!stringValid&&!numberValid)error="Invalid supported_high_word";}
  if(!error.isEmpty()){setProperty("pgn_engine_module_error",error);status_->setText("Module inspection rejected: "+error);return false;}
  QList<QStringList> rows{{"evidence_scope","Producer declaration only; not qualification or application"},{"observed_utc",observedUtc.isEmpty()?QString("Unavailable"):observedUtc},{"artifact_sha256",artifact.isEmpty()?QString("Unavailable"):artifact},{"applied","No application evidence received"}};
  for(auto i=input.begin();i!=input.end();++i)rows.append({"declared."+i.key(),jsonText(i.value())});stableRows(module_,rows);
  setProperty("pgn_engine_module_capabilities",input);setProperty("pgn_engine_module_observed_utc",observedUtc);setProperty("pgn_engine_module_artifact_sha256",artifact);setProperty("pgn_engine_module_error",QVariant());
  status_->setText("Module declaration inspected. No engine switch requested or applied; running source is unchanged.");tabs_->setCurrentWidget(module_);return true;
 }
 void bindModuleActions(std::function<void(const QJsonObject&)> handler){moduleHandler_=std::move(handler);if(moduleSelector_)moduleCommand({{"action","module_list"}});}
 bool addModuleFile(const QString& path){
  if(!module_||!moduleHandler_)return false;
  QString error;const auto input=readSmall(path,error);
  const auto capabilities=input.value("schema")=="pgn-engine-package-1"?input.value("capabilities").toObject():input;
  if(!error.isEmpty()||!module(capabilities,{},{})){moduleStatus_->setText("Module registration refused: "+(error.isEmpty()?QString("Invalid declaration"):error));return false;}
  moduleCommand({{"action","module_register"},{"package",input},{"source_ref",path}});return true;
 }
 void moduleRegistry(const QJsonObject& packet){
  if(!moduleSelector_)return;
  const auto id=packet.value("request_id").toString();
  const auto action=modulePending_.take(id);
  // The 5s hint retires bounded pending entries, not the last page UUID.
  // A queued native read may finish later; accept only that exact latest
  // page/error, never an unknown UUID or an older page replaced by Reload.
  const bool latestPageReply=!id.isEmpty()&&id==moduleLatestPage_&&
   (packet.value("page").isObject()||!packet.value("error").toString().isEmpty());
  if(action.isEmpty()&&id!="initial-module-catalogue"&&!latestPageReply)return;
  if(packet.contains("page")&&id=="initial-module-catalogue"&&!modulePending_.isEmpty())return;
  if(packet.contains("page")&&!moduleLatestPage_.isEmpty()&&id!=moduleLatestPage_&&id!="initial-module-catalogue")return;
  setProperty("pgn_engine_module_registry",packet);
  if(!packet.value("error").toString().isEmpty()){moduleStatus_->setText("Module catalogue refused: "+packet.value("error").toString()+" · current source unchanged");return;}
  if(packet.contains("page")){
   const auto page=packet.value("page").toObject();moduleSelector_->clear();
   for(const auto value:page.value("items").toArray()){
    const auto item=value.toObject();moduleSelector_->addItem(item.value("module_id").toString()+" · "+item.value("descriptor_sha256").toString().left(8)+" · declaration only",item.value("module_key").toString());
   }
   moduleNextCursor_=page.value("next_cursor").toString();
   findChild<QPushButton*>("pgn-engine-module-next-page")->setEnabled(!moduleNextCursor_.isEmpty());
   setProperty("pgn_engine_module_page_size",moduleSelector_->count());
   setProperty("pgn_engine_module_catalogue_loaded",true);
   const auto last=page.value("latest_request").toObject();
   if(!last.isEmpty()){
    moduleLastSelection_=last.value("request_id").toString();
    findChild<QPushButton*>("pgn-engine-module-receipt")->setEnabled(!moduleLastSelection_.isEmpty());
    setProperty("pgn_engine_module_selection_receipt",last);
   }
   moduleStatus_->setText("Local module declarations loaded. They are not qualified executors or applied switches.");
  }
  if(packet.contains("selection")){
   setProperty("pgn_engine_module_selection_receipt",packet.value("selection").toObject());
   moduleStatus_->setText("Module request saved: controller qualification/admission required. No engine, GPU or reservation was changed.");
  }
 }
private:
 static QString shortCard(QString name){return name.remove("NVIDIA ").remove("GeForce ");}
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
 void moduleCommand(QJsonObject command){
  if(!moduleHandler_){if(moduleStatus_)moduleStatus_->setText("Module catalogue service unavailable; current source unchanged");return;}
  if(modulePending_.size()>=16){moduleStatus_->setText("Waiting for module service replies. No additional request sent; current source unchanged.");return;}
  const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces),action=command.value("action").toString();
  command.insert("request_id",id);modulePending_.insert(id,action);
  if(action=="module_select"){
   moduleLastSelection_=id;findChild<QPushButton*>("pgn-engine-module-receipt")->setEnabled(true);
   setProperty("pgn_engine_module_selection_request_id",id);
  }
  if(action=="module_list"||action=="module_register")moduleLatestPage_=id;
  QTimer::singleShot(5000,this,[this,id]{if(!modulePending_.take(id).isEmpty())moduleStatus_->setText("Module request outcome unconfirmed · "+id+" · reload or inspect its receipt before retrying. Current source unchanged.");});
  moduleStatus_->setText("Module request pending · "+id+" · current source unchanged");moduleHandler_(command);
 }
 void begin(){const auto s=counter(latest_);if(!s){status_->setText("Mining does not give its counters yet: the measurement did not start. Try again in a few seconds.");return;}setProperty("pgn_benchmark_error",QVariant());first_=s;firstHardware_=hardwareSnapshot_;seconds_->begin();measure_->setEnabled(false);cancel_->show();cancel_->setEnabled(true);timeout_->start(45000);status_->setText("Measuring for 30 seconds. The GPU keeps its current job.");}
 void finishError(const QString& error){first_.reset();timeout_->stop();if(bench_){seconds_->stop();cancel_->setEnabled(false);cancel_->hide();measure_->setEnabled(bool(counter(latest_)));}status_->setText(error);setProperty("pgn_benchmark_error",error);}
 void history(bool fresh=false){if(!bench_)return;history_->setRowCount(0);receipts_={};QDir directory(pgn::app::mutableDataRoot(root_)+"/runtime/benchmarks");const auto files=directory.entryInfoList({"*.json"},QDir::Files,QDir::Time);
  for(int n=0;n<std::min(int(files.size()),200);++n){QString error;const auto r=readSmall(files[n].absoluteFilePath(),error);if(r.value("schema")!="pgn-source-window-benchmark-v1")continue;receipts_.append(r);measurementRow(history_,r);}
  setProperty("pgn_benchmark_saved_count",receipts_.size());
  auto overview=pgn::ui::benchmarkOverview(receipts_);
  if(overview.isEmpty())overview.append({"No measurement saved yet","Press \"Measure 30 seconds\" while mining","0","","",""});
  const auto note=pgn::ui::benchmarkNote(receipts_);note_->setVisible(!note.card.isEmpty());mark_->setText(note.mark);mark_->setVisible(!note.mark.isEmpty());
  mark_->setStyleSheet(QString("font:700 44px 'Segoe UI';color:%1").arg(note.trend<0?"#ffbd69":"#69efc5"));verdict_->setText(shortCard(note.card)+QString::fromUtf8(" \u00b7 ")+note.verdict);compared_->setText(note.details.join('\n'));
  known_=benchmarkCards(receipts_);cards_->show(known_);cards_->setVisible(known_.size()>1);chooseCard(fresh);
  stableRows(overview_,overview);overview_->setVisible(!known_.isEmpty());setProperty("pgn_benchmark_overview_rows",int(overview.size()));
 }
 void exportSelected(){QJsonObject object;if(bench_){const int selected=history_->currentRow();if(selected<0||selected>=receipts_.size()){status_->setText("Select a saved measurement to export.");return;}object=receipts_[selected].toObject();}
  else{if(latest_.runId.isEmpty()){status_->setText("No source profile available to export.");return;}object={{"schema","pgn-source-profile-v1"},{"profile",profile(latest_)},{"applied",false}};}
  const QString path=QFileDialog::getSaveFileName(this,"Export exact PGN source evidence",{},"JSON(*.json)");if(path.isEmpty())return;QString error;if(!save(path,object,error)){status_->setText("Export failed: "+error);return;}status_->setText("Export saved. Runtime and mining are unchanged.");
 }
 QString root_;bool bench_;QWidget* actions_{};QLabel *status_{},*mark_{},*verdict_{},*compared_{};QFrame* note_{};QTableWidget *overview_{},*source_{},*hardware_{},*history_{},*imported_{},*module_{};QTabWidget* tabs_{};QWidget* memory_{};QPushButton *measure_{},*cancel_{};QTimer* timeout_{};screens::SecondsTrack* seconds_{};
 BenchmarkCardBars* cards_{};BenchmarkSpeedChart* speeds_{};QHBoxLayout* chips_{};QList<BenchmarkCard> known_;QStringList chipsFor_;QString chosen_;
 FrontierTelemetrySnapshot latest_;std::optional<Sample> first_;QJsonObject hardwareSnapshot_,firstHardware_,importedProfile_;QJsonArray receipts_;
 QComboBox* moduleSelector_{};QLabel* moduleStatus_{};QString moduleNextCursor_,moduleLatestPage_,moduleLastSelection_;QHash<QString,QString> modulePending_;std::function<void(const QJsonObject&)> moduleHandler_;
};
}
QWidget* createBenchmarkView(const QString& root,QWidget* p){return new Tools(root,true,p);}
QWidget* createEngineConfigurationView(const QString& root,QWidget* p){return new Tools(root,false,p);}
void presentEngineTools(QWidget* w,const FrontierTelemetrySnapshot& v){if(auto* t=dynamic_cast<Tools*>(w))t->device(v);}
void presentBenchmarkResources(QWidget* w,const FrontierResourceTelemetrySnapshot& v){if(auto* t=dynamic_cast<Tools*>(w))t->resources(v);}
bool importEngineProfile(QWidget* w,const QString& path){if(auto* t=dynamic_cast<Tools*>(w))return t->import(path);return false;}
bool presentEngineModuleCapabilities(QWidget* w,const QJsonObject& capabilities,const QString& observedUtc,const QString& artifact){if(auto* t=dynamic_cast<Tools*>(w))return t->module(capabilities,observedUtc,artifact);return false;}
void bindEngineModuleActions(QWidget* w,std::function<void(const QJsonObject&)> handler){if(auto* t=dynamic_cast<Tools*>(w))t->bindModuleActions(std::move(handler));}
bool addEngineModuleDescriptor(QWidget* w,const QString& path){if(auto* t=dynamic_cast<Tools*>(w))return t->addModuleFile(path);return false;}
void presentEngineModuleRegistry(QWidget* w,const QJsonObject& receipt){if(auto* t=dynamic_cast<Tools*>(w))t->moduleRegistry(receipt);}
}
