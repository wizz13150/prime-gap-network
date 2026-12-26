#include "ui/engine_tools_view.h"
#include "telemetry.h"
#include "horizon_workspace_style.h"
#include <QApplication>
#include <QTemporaryDir>
#include <QPushButton>
#include <QTableWidget>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QDir>
#include <QFileDialog>
#include <QTimer>
#include <QLabel>
#include <iostream>
#include <memory>
int main(int argc,char** argv){
 QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
 QApplication app(argc,argv);app.setStyleSheet(HorizonWorkspaceControlStyle());QTemporaryDir root;
 std::unique_ptr<QWidget> bench(pgn::ui::createBenchmarkView(root.path())),config(pgn::ui::createEngineConfigurationView(root.path()));
 bench->resize(1280,720);bench->show();app.processEvents();
 auto* measure=bench->findChild<QPushButton*>("pgn-benchmark-measure");auto* cancel=bench->findChild<QPushButton*>("pgn-benchmark-cancel");
 FrontierTelemetrySnapshot source;source.authoritative=true;source.runId="actual-run";source.gpuUuid="actual-gpu";source.gpuName="RTX3060";source.domainStart="199999990000000000000";source.domainEnd="200000000000000000000";source.engineProfile="GPU WALK";source.engineId="pgn-native-walk";
 source.observedUtc=QDateTime::currentDateTimeUtc();source.rowsCompleted="100";source.cumulativeGapCandidates="10";
 source.raw={{"pgn_process_running",true},{"pgn_clock_namespace","test-source-clock"},{"pgn_source_time_ns","1000000000"},{"pgn_cumulative_tests","25"}};
 pgn::ui::presentEngineTools(bench.get(),source);pgn::ui::presentEngineTools(config.get(),source);
 auto* sourceTable=bench->findChild<QTableWidget*>("pgn-engine-source");auto* sourceCell=sourceTable->item(0,0);sourceTable->setCurrentCell(0,0);sourceTable->selectRow(0);pgn::ui::presentEngineTools(bench.get(),source);
 if(sourceCell!=sourceTable->item(0,0)||sourceTable->currentRow()!=0)return 15;
 const auto fieldLabel=[](const QString& key){return QHash<QString,QString>{{"start","Range start"},{"end","Range end"},{"version","Version"},{"number_bits","Size of the numbers (bits)"},{"engine_artifact_sha256","Engine file (SHA-256)"}}.value(key);};
 const auto profileValue=[&](const QString& key){for(int i=0;i<sourceTable->rowCount();++i)if(sourceTable->item(i,0)->text()==fieldLabel(key))return sourceTable->item(i,1)->text();return QString{};};
 const auto startText=profileValue("start"),endText=profileValue("end");
 if(!startText.startsWith(source.domainStart+"\n")||!startText.contains("e20")||!startText.contains("2^")||startText==endText)return 24;
 for(int row=0;row<sourceTable->rowCount();++row)if(sourceTable->item(row,0)->text()=="Range start"&&sourceTable->rowHeight(row)<4*sourceTable->fontMetrics().lineSpacing())return 25;
 const auto originalStart=source.domainStart,originalEnd=source.domainEnd;
 source.domainStart="39614081257132168796771971072";source.domainEnd="39614081257132168796771975168";
 pgn::ui::presentEngineTools(bench.get(),source);const auto exact=bench->property("pgn_engine_profile").toJsonObject();
 if(exact.value("start")!=source.domainStart||exact.value("end")!=source.domainEnd||profileValue("start").split('\n').value(2)==profileValue("end").split('\n').value(2))return 26;
 source.domainStart=originalStart;source.domainEnd=originalEnd;pgn::ui::presentEngineTools(bench.get(),source);
 if(profileValue("version")!="Unavailable"||profileValue("engine_artifact_sha256")!="Unavailable"||profileValue("number_bits")!="Unavailable")return 17;
 source.numberBits=68;pgn::ui::presentEngineTools(bench.get(),source);
 if(profileValue("number_bits")!="68"||profileValue("version")!="Unavailable")return 18;
 auto* overview=bench->findChild<QTableWidget*>("pgn-benchmark-overview");
 if(!overview||overview->rowCount()!=1||overview->item(0,0)->text()!="No measurement saved yet")return 91;
 if(!measure->isEnabled())return 2;measure->click();if(measure->isEnabled()||!cancel->isEnabled())return 3;
 source.raw["pgn_source_time_ns"]="30000000000";source.rowsCompleted="5900";source.raw["pgn_cumulative_tests"]="5825";source.cumulativeGapCandidates="20";
 pgn::ui::presentEngineTools(bench.get(),source);if(bench->property("pgn_benchmark_saved_count").toInt())return 4;
 source.raw["pgn_source_time_ns"]="31000000000";source.rowsCompleted="6100";source.raw["pgn_cumulative_tests"]="6025";source.cumulativeGapCandidates="22";
 pgn::ui::presentEngineTools(bench.get(),source);
 auto receipt=bench->property("pgn_benchmark_last_receipt").toJsonObject();
 if(receipt["positions"].toString()!="6000"||receipt["tests"].toString()!="6000"||receipt["retained_gaps"].toString()!="12"||receipt["positions_per_second"].toDouble()!=200||receipt["source_seconds"].toDouble()!=30||receipt["network_published"].toBool()||receipt["controlled_comparison"].toBool())return 5;
 if(bench->property("pgn_benchmark_saved_count").toInt()!=1||!measure->isEnabled()||cancel->isEnabled())return 6;
 auto* measured=bench->findChild<QTableWidget*>("pgn-benchmark-history");
 if(measured->columnCount()!=8||measured->item(0,2)->text()!="200 pos/s"||measured->item(0,6)->text()!="30.0 s"||measured->item(0,5)->text()!="12"||!measured->item(0,4)->toolTip().contains("6000\n")||!measured->item(0,4)->toolTip().contains("6.0000e3")||!measured->item(0,4)->toolTip().contains("2^"))return 27;
 // The Overview says the saved measurement in plain words, and asks for two more before judging steadiness.
 if(overview->rowCount()!=1||overview->item(0,2)->text()!="1"||overview->item(0,3)->text()!="200 positions per second"||!overview->item(0,4)->text().startsWith("Measure 2 more"))return 92;
 // The mark of the card: none for a first measurement, then 1000 for the middle of the earlier ones.
 auto* mark=bench->findChild<QLabel*>("pgn-benchmark-mark");auto* verdict=bench->findChild<QLabel*>("pgn-benchmark-verdict");auto* pages=bench->findChild<QTabWidget*>("pgn-engine-tools-tabs");
 if(!mark->isHidden()||!verdict->text().contains("First measurement"))return 93;
 const auto shot=[&](const char* name){pages->setCurrentIndex(1);app.processEvents();if(argc>1)bench->grab().save(QString::fromLocal8Bit(argv[1])+"/"+name);};shot("benchmark-note-1.png");if(measure->height()<measure->sizeHint().height()||measure->height()<20)return 96;
 pages->setCurrentIndex(5);app.processEvents();const bool memoryFits=pages->height()>=pages->currentWidget()->minimumSizeHint().height();pages->setCurrentIndex(1);if(!memoryFits)return 97;
 const QString folder=root.path()+"/data/runtime/benchmarks/";
 for(int n=1;n<=4;++n){auto earlier=receipt;auto who=earlier["profile"].toObject();if(n==4){who["gpu_uuid"]="other-gpu";who["gpu_name"]="RTX3090";}earlier["profile"]=who;earlier["positions_per_second"]=n==4?400.:160.;earlier["observed_utc"]=QString("2026-12-0%1T10:00:00.000Z").arg(n);
  QFile file(folder+QString("earlier-%1.json").arg(n));if(!file.open(QIODevice::WriteOnly))return 94;file.write(QJsonDocument(earlier).toJson());file.close();}
 bench->findChild<QPushButton*>("pgn-benchmark-refresh")->click();shot("benchmark-note-4.png");
 if(mark->isHidden()||mark->text()!="1250"||!verdict->text().endsWith("25.0 % faster than usual")||!bench->findChild<QLabel*>("pgn-benchmark-compared")->text().contains("0.50 times the speed of the RTX3090"))return 95;
 for(int n=1;n<=4;++n)QFile::remove(folder+QString("earlier-%1.json").arg(n));bench->findChild<QPushButton*>("pgn-benchmark-refresh")->click();

 // The next range of the card starts the 30 seconds again, an audit makes them wait, another card changes nothing,
 // and another engine ends them.
 auto* status=bench->findChild<QLabel*>("pgn-tools-status");
 measure->click();source.runId="next-range";source.raw["pgn_source_time_ns"]="62000000000";pgn::ui::presentEngineTools(bench.get(),source);
 if(bench->property("pgn_benchmark_saved_count").toInt()!=1||bench->property("pgn_benchmark_error").isValid()||!cancel->isEnabled()||!status->text().contains("start again"))return 7;
 source.raw["pgn_work_role"]="audit";pgn::ui::presentEngineTools(bench.get(),source);
 if(!cancel->isEnabled()||!status->text().contains("computing an audit"))return 70;
 source.raw["pgn_work_role"]="search";
 {auto other=source;other.gpuUuid="second-gpu";other.gpuName="RTX3090";other.engineId="other-engine";pgn::ui::presentEngineTools(bench.get(),other);}
 if(!cancel->isEnabled()||bench->property("pgn_benchmark_error").isValid())return 71;
 source.engineId="other-engine";pgn::ui::presentEngineTools(bench.get(),source);
 if(cancel->isEnabled()||!bench->property("pgn_benchmark_error").toString().contains("identity"))return 72;
 source.engineId="pgn-native-walk";pgn::ui::presentEngineTools(bench.get(),source);
 measure->click();cancel->click();if(cancel->isEnabled()||!measure->isEnabled())return 8;
 FrontierResourceTelemetrySnapshot resources;resources.valid=true;resources.observedUtc=QDateTime::currentDateTimeUtc();FrontierResourceDevice d;d.name="RTX3060";d.deviceId="actual-gpu";d.smClockMhz=1800.;resources.devices.append(d);pgn::ui::presentBenchmarkResources(bench.get(),resources);
 auto* hardware=bench->findChild<QTableWidget*>("pgn-benchmark-hardware");if(hardware->rowCount()!=1||hardware->item(0,1)->text()!="1800"||hardware->item(0,2)->text()!="Unavailable")return 9;
 auto* hardwareCell=hardware->item(0,0);pgn::ui::presentBenchmarkResources(bench.get(),resources);if(hardwareCell!=hardware->item(0,0))return 16;
 const QJsonObject input{{"schema","pgn-source-profile-v1"},{"profile",QJsonObject{{"engine","pgn-native-walk"},{"start",source.domainStart},{"end",source.domainEnd},{"ssh_key","NEVER_IMPORT"},{"command","NOT_EXECUTABLE"}}}};
 const auto path=root.path()+"/input.json";QFile file(path);if(!file.open(QIODevice::WriteOnly))return 10;file.write(QJsonDocument(input).toJson());file.close();
 if(!pgn::ui::importEngineProfile(config.get(),path))return 11;const auto imported=config->property("pgn_engine_imported_profile").toJsonObject();
 if(imported.contains("ssh_key")||imported.contains("command")||config->property("pgn_engine_actual_run").toString()!="actual-run")return 12;
 auto* importedTable=config->findChild<QTableWidget*>("pgn-engine-imported-profile");bool found=false;
 for(int row=0;row<importedTable->rowCount();++row)if(importedTable->item(row,0)->text()=="Range start"){found=true;const auto text=importedTable->item(row,1)->text();if(!text.startsWith(source.domainStart+"\n")||!text.contains("2^"))return 28;}
 if(!found||imported.value("start").toString()!=source.domainStart||imported.value("end").toString()!=source.domainEnd)return 29;

 if(!file.open(QIODevice::WriteOnly|QIODevice::Truncate))return 13;file.write("{}");file.close();if(pgn::ui::importEngineProfile(config.get(),path))return 13;
 if(bench->minimumSizeHint().height()>600)return 14;
 if(!bench->findChild<QWidget*>("pgn-benchmark-cpu-page")||!bench->findChild<QWidget*>("pgn-benchmark-cpu-scroll"))return 93;
 // Exercise the actual export buttons and file-dialog acceptance. The test
 // uses Qt's picker for deterministic offscreen QA, not a parallel exporter.
 const auto exportThroughDialog=[&](QWidget* view,const QString& path){
  bool accepted=false;
  QTimer::singleShot(0,[&]{if(auto* picker=qobject_cast<QFileDialog*>(app.activeModalWidget())){picker->selectFile(path);accepted=true;QMetaObject::invokeMethod(picker,"accept",Qt::QueuedConnection);}});
  QTimer::singleShot(2000,[&]{if(auto* picker=qobject_cast<QFileDialog*>(app.activeModalWidget()))picker->reject();});
  view->findChild<QPushButton*>("pgn-tools-export")->click();
  return accepted&&QFile::exists(path);
 };
 auto* history=bench->findChild<QTableWidget*>("pgn-benchmark-history");history->selectRow(0);
 const auto benchmarkExport=root.path()+"/benchmark-export.json",profileExport=root.path()+"/profile-export.json";
 if(!exportThroughDialog(bench.get(),benchmarkExport)||!exportThroughDialog(config.get(),profileExport))return 19;
 QFile exported(benchmarkExport);if(!exported.open(QIODevice::ReadOnly))return 20;
 const auto saved=QJsonDocument::fromJson(exported.readAll()).object();
 if(saved!=receipt)return 21;
 QFile exportedProfile(profileExport);if(!exportedProfile.open(QIODevice::ReadOnly))return 22;
 const auto savedProfile=QJsonDocument::fromJson(exportedProfile.readAll()).object();
 if(savedProfile.value("schema")!="pgn-source-profile-v1"||savedProfile.value("applied").toBool(true)||savedProfile.value("profile").toObject().contains("ssh_key"))return 23;
 if(argc>1){for(int width:{820,1380}){bench->resize(width,760);app.processEvents();bench->grab().save(QString::fromLocal8Bit(argv[1])+QString("/source-notation-%1.png").arg(width));}}
 std::cout<<"PASS actual30s raw source benchmark/save/identity guard/cancel/hardware unknown/import whitelist; no runtime mutation\n";return 0;
}
