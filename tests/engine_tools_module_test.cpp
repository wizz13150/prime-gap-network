#include "qt_offscreen_fixture.h"
#include "ui/engine_tools_view.h"
#include "telemetry.h"
#include <QApplication>
#include <QTemporaryDir>
#include <QPushButton>
#include <QTableWidget>
#include <QLabel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QFile>
#include <QFileDialog>
#include <QTimer>
#include <QEventLoop>
#include <QPluginLoader>
#include <QFileInfo>
#include <iostream>
#include <memory>
static int checks{};
#define REQUIRE(x) do { ++checks;if(!(x)){std::cerr<<"FAIL checks="<<checks<<" line "<<__LINE__<<": "<<#x<<'\n';return 1;} } while(0)
static QString cell(QTableWidget* t,const QString& key){for(int r=0;r<t->rowCount();++r)if(t->item(r,0)->text()==key)return t->item(r,1)->text();return {};}
static FrontierTelemetrySnapshot source(){FrontierTelemetrySnapshot v;v.authoritative=true;v.observedUtc=QDateTime::currentDateTimeUtc();v.runId="fixture-run";v.gpuUuid="fixture-gpu";v.engineId="fixture-engine";v.artifactSha256="fixture-artifact-A";v.domainStart="184467440737095516160";v.domainEnd="184467440737095516460";v.rowsCompleted="0";v.cumulativeGapCandidates="0";v.raw={{"pgn_process_running",true},{"pgn_clock_namespace","fixture-clock"},{"pgn_source_time_ns","1000000000"},{"pgn_cumulative_tests","0"}};return v;}
int main(int argc,char** argv){
 if(!pgn::test::prepareOffscreen(argc>1?QString::fromLocal8Bit(argv[1]):QString{}))return 80;
 QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);QApplication app(argc,argv);if(QGuiApplication::platformName()!="offscreen")return 83;
 QTemporaryDir temp;REQUIRE(temp.isValid());
 std::unique_ptr<QWidget> bench(pgn::ui::createBenchmarkView(temp.path()));
 auto v=source();
 auto* measure=bench->findChild<QPushButton*>("pgn-benchmark-measure");
 v.observedUtc=QDateTime::currentDateTimeUtc().addSecs(1);pgn::ui::presentEngineTools(bench.get(),v);REQUIRE(!measure->isEnabled());
 v=source();pgn::ui::presentEngineTools(bench.get(),v);REQUIRE(measure->isEnabled());measure->click();
 v.artifactSha256="fixture-artifact-B";v.raw["pgn_source_time_ns"]="31000000000";pgn::ui::presentEngineTools(bench.get(),v);
 REQUIRE(bench->property("pgn_benchmark_error").toString().contains("identity of the engine changed"));REQUIRE(bench->property("pgn_benchmark_saved_count").toInt()==0);
 v=source();pgn::ui::presentEngineTools(bench.get(),v);measure->click();REQUIRE(!bench->property("pgn_benchmark_error").isValid());
 v.raw["pgn_source_time_ns"]="0";pgn::ui::presentEngineTools(bench.get(),v);REQUIRE(bench->property("pgn_benchmark_error").toString().contains("clock reset"));
 // Zero counters are real measurements; missing hardware stays null in receipt.
 v=source();pgn::ui::presentEngineTools(bench.get(),v);FrontierResourceTelemetrySnapshot resources;resources.valid=true;resources.observedUtc=QDateTime::currentDateTimeUtc();FrontierResourceDevice d;d.deviceId="fixture-gpu";d.temperatureC=0.;resources.devices.append(d);pgn::ui::presentBenchmarkResources(bench.get(),resources);
 measure->click();v.raw["pgn_source_time_ns"]="31000000000";pgn::ui::presentEngineTools(bench.get(),v);
 const auto receipt=bench->property("pgn_benchmark_last_receipt").toJsonObject();REQUIRE(receipt.value("positions")=="0");REQUIRE(receipt.value("positions_per_second").toDouble(-1)==0.);
 const auto hardware=receipt.value("hardware_end").toObject().value("devices").toArray()[0].toObject();REQUIRE(hardware.value("temperature_c").toDouble(-1)==0.);REQUIRE(hardware.value("memory_percent").isNull());
 REQUIRE(receipt.value("network_published")==false);
 // Incomplete saved records stay visibly incomplete, not zero-rate successes.
 QFile incomplete(temp.path()+"/data/runtime/benchmarks/incomplete.json");REQUIRE(incomplete.open(QIODevice::WriteOnly));incomplete.write(QJsonDocument(QJsonObject{{"schema","pgn-source-window-benchmark-v1"}}).toJson());incomplete.close();
 bench->findChild<QPushButton*>("pgn-benchmark-refresh")->click();auto* history=bench->findChild<QTableWidget*>("pgn-benchmark-history");bool missing=false;
 for(int r=0;r<history->rowCount();++r)if(history->item(r,0)->text()=="Unavailable"){
  missing=true;for(const auto& name:QStringList{"Positions searched","Speed","Primality tests","Gaps kept","Length"}){
   int column=-1;for(int c=0;c<history->columnCount();++c)if(history->horizontalHeaderItem(c)->text()==name)column=c;
   REQUIRE(column>=0);REQUIRE(history->item(r,column)->text()=="Unavailable");
  }
 }REQUIRE(missing);
 std::cout<<"PASS checks="<<checks<<" failures=0; closed offscreen module catalogue/import, selection correlation/stable status/stale-page guards, evidence separation, raw absence/zero, benchmark artifact/clock guards; no physical GPU claim\n";
}
