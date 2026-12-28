// R23. The benchmark page opens twice on the same isolated data root.
// The in-memory W1 fake responds with the bundled answers, never a computation.
#include "mining/benchmark_cpu_runner.h"
#include "mining/benchmark_workload.h"
#include "ui/benchmark_cpu_page.h"
#include "ui/tab_pages.h"
#include <QApplication>
#include <QEventLoop>
#include <QFile>
#include <QJsonDocument>
#include <QResource>
#include <QSettings>
#include <QTimer>
#include <QTableWidget>
#include <QPushButton>
#include <QTabWidget>
#include <iostream>

// The transport provides a repeatable elapsed time to the runner's public
// clock hook. Real scheduling of a zero-work reply is not a CPU measurement.
static void installFixtureClock(){
    for(auto* page:QApplication::allWidgets()){
        if(page->objectName()!="pgn-benchmark-cpu-page")continue;
        for(auto* child:page->children()){
            if(auto* runner=dynamic_cast<pgn::mining::bench::BenchmarkCpuRunner*>(child)){
                runner->nowNs=[now=qint64{}]() mutable { return now+=1000000000; };
                return;
            }
        }
    }
    std::abort();
}

/* TRANSPORT */

static int requests=0;
static bool corrupt=false;
static std::unique_ptr<CpuLineTransport> fixtureTransport(){
    ++requests;
    auto fake=std::make_unique<Fake>();
    fake->wrongGap=corrupt;
    return fake;
}

/* VIEW */

int main(int argc,char** argv){
    QApplication app(argc,argv);
    app.setOrganizationName("Isolated");
    app.setApplicationName("Bench");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,QDir::currentPath());
    if(argc!=2||app.platformName()!="offscreen"||QDir::currentPath()!=QDir::fromNativeSeparators(qEnvironmentVariable("PGN_HORIZON_HOME")))return 2;
    if(!QResource::registerResource(QCoreApplication::applicationDirPath()+"/bench.rcc"))return 3;
    QFile source(QString::fromLatin1(WorkloadCpuResource));
    if(!source.open(QIODevice::ReadOnly))return 4;
    ::table=QJsonDocument::fromJson(source.readAll()).object();
    const auto root=QDir::currentPath();
    corrupt=QString::fromLatin1(argv[1])=="wrong";
    QJsonObject result;
    for(int pass=0;pass<2;++pass){
        QTabWidget host;
        auto* tabs=&host;
        auto* tabPages=pgn::ui::tabPages(tabs);
        /* TAB */
        host.resize(1320,880);
        host.show();
        app.processEvents();
        auto* internal=benchmark->findChild<QTabWidget*>("pgn-engine-tools-tabs");
        auto* page=benchmark->findChild<QWidget*>("pgn-benchmark-cpu-page");
        auto* button=benchmark->findChild<QPushButton*>("pgn-benchmark-cpu-run");
        auto* history=benchmark->findChild<QTableWidget*>("pgn-benchmark-cpu-history");
        auto* phase=benchmark->findChild<QLabel*>("pgn-benchmark-cpu-phase");
        if(!internal||!page||!button||!history||!phase)return 5;
        auto capture=[&]{
            QStringList row;
            if(history->rowCount())for(int c=0;c<history->columnCount();++c)row<<history->item(0,c)->text();
            return QJsonObject{{"tab",tabs->tabText(tabs->currentIndex())},{"panel",internal->tabText(internal->currentIndex())},
                {"visible",page->isVisible()&&history->isVisible()},{"enabled",button->isEnabled()},
                {"phase",phase->text()},{"calls",requests},{"workload",page->property("pgn_benchmark_cpu_workload").toString()},
                {"rows",history->rowCount()},{"record",QJsonArray::fromStringList(row)}};
        };
        // Benchmark opens on its overview; the CPU score is one tab away.
        if(internal->tabText(internal->currentIndex())!="Overview")return 7;
        for(int n=0;n<internal->count();++n)if(internal->tabText(n)=="CPU score")internal->setCurrentIndex(n);
        app.processEvents();
        result.insert(pass?"reopened":"fresh",capture());
        if(pass)break;
        button->click();
        if(!waitOutcome(page))return 6;
        result.insert("after",capture());
        result.insert("result",page->property("pgn_benchmark_cpu_outcome").toString());
        result.insert("receipt",page->property("pgn_benchmark_cpu_last").toJsonObject());
    }
    result.insert("sha",::table.value("sha256"));
    std::cout<<QJsonDocument(result).toJson(QJsonDocument::Compact).constData()<<'\n';
}
