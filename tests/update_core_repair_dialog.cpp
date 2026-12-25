// D31. Real dialog and QProcess transport, inert helper replies only.
#include "ui/component_versions_dialog.h"
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QThread>
#include <iostream>
#include <iterator>

namespace pgn::ui {
struct ComponentVersionsDialogTest {
    static void attach(ComponentVersionsDialog& dialog) {
        dialog.createService({QCoreApplication::applicationFilePath(),
            {{"network","testnet"},{"genesis_hash",QString(64,'5')},{"abi","qa.1"},
             {"compatibility_set","qa.cohort"},{"owned_update_protocol",1}}});
    }
    static bool idle(const ComponentVersionsDialog& dialog) {
        return !dialog.localBusy_ && !dialog.busy_ && !dialog.installStarted_;
    }
    static QJsonObject pending(const ComponentVersionsDialog& dialog) {
        return dialog.preparedRequest_;
    }
};
}

static int helper() {
    const std::string input{std::istreambuf_iterator<char>(std::cin),{}};
    const auto request=QJsonDocument::fromJson(QByteArray::fromStdString(input)).object();
    const auto selected=request.value("selected").toArray();
    if(request.value("action")!="prepare_install")return 2;
    QFile events(qEnvironmentVariable("PGN_HORIZON_HOME")+"/requests");
    if(!events.open(QIODevice::WriteOnly|QIODevice::Append))return 3;
    events.write(QJsonDocument(selected).toJson(QJsonDocument::Compact)+'\n');
    if(selected==QJsonArray{"gpu"}){
        std::cout << QJsonDocument(QJsonObject{
            {"schema","PGN_UPDATE_HELPER_ERROR_V1"},{"error_type","StageError"},
            {"installation_committed",false},{"installation_performed",false},
            {"error",qEnvironmentVariable("PGN_TEST_CORE_REFUSAL")}}).toJson().constData();
        return 1;
    }
    if(selected!=QJsonArray{"core","gpu"})return 4;
    std::cout << R"({"schema":"PGN_UPDATE_INSTALL_PREPARATION_V1","publisher_authenticated":true})";
    return 0;
}

int main(int argc,char** argv){
    if(qEnvironmentVariableIsSet("PGN_TEST_DIALOG_HELPER"))return helper();
    QApplication app(argc,argv);
    qputenv("PGN_TEST_DIALOG_HELPER","1");
    using Access=pgn::ui::ComponentVersionsDialogTest;
    pgn::ui::ComponentVersionsContext context;
    context.testnet=true;
    context.fetchOnOpen=false;
    const auto root=qEnvironmentVariable("PGN_HORIZON_HOME");
    context.applicationRoot=root;
    context.mutableDataRoot=root+"/data";
    context.manifestPath=root+"/components.json";
    for(const QString id:{"ui","core","gpu","cpu"}){
        context.codeRoots[id]=root;
        context.primaryPrograms[id]=root+"/"+id+".exe";
    }
    pgn::ui::ComponentVersionsDialog dialog(context);
    Access::attach(dialog);
    dialog.show();
    const auto settle=[&]{
        QElapsedTimer timer;
        timer.start();
        do {
            app.processEvents();
            if(Access::idle(dialog))return true;
            QThread::msleep(5);
        }while(timer.elapsed()<10000);
        return false;
    };
    const auto catalog=[&](QString gpuVersion){
        QJsonArray rows;
        for(const QString id:{"ui","core","gpu","cpu"})
            rows.append(QJsonObject{{"id",id},{"version",id=="gpu"?gpuVersion:"1.0"}});
        dialog.presentPublished({{"schema","PGN_AUTHENTICATED_COMPONENT_VIEW_V1"},
                                 {"publisher_authenticated",true},{"components",rows}});
    };
    auto* table=dialog.findChild<QTableWidget*>("pgn-components-table");
    auto* download=dialog.findChild<QPushButton*>("pgn-components-prepare");
    auto* install=dialog.findChild<QPushButton*>("pgn-components-install");
    auto* all=dialog.findChild<QPushButton*>("pgn-components-select-all");
    auto* status=dialog.findChild<QLabel*>("pgn-components-status");
    const auto core=[&]{return table->item(1,0);};
    const auto repairable=[&]{return bool(core()->flags()&Qt::ItemIsUserCheckable);};
    const auto check=[](bool pass,const char* message){
        if(!pass){std::cerr << message << '\n';std::exit(1);}
    };
    const auto capture=[&](const QString& name){
        const auto output=qEnvironmentVariable("PGN_TEST_UPDATE_CAPTURES");
        if(output.isEmpty())return;
        app.processEvents();
        const auto image=dialog.grab();
        check(QDir().mkpath(output)&&image.save(QDir(output).filePath(name+".png")),"Could not save update capture");
        std::cout<<name.toStdString()<<" "<<image.width()<<"x"<<image.height()<<'\n';
    };
    check(settle(),"Initial inventory did not finish");
    catalog("1.0");
    all->click();
    download->click();
    check(!repairable()&&!download->isEnabled()&&!QFile::exists(root+"/requests"),
          "A current installation must have no work to perform");
    catalog("1.1");
    check(!repairable()&&table->item(2,0)->checkState()==Qt::Checked,"GPU update missing");
    download->click();
    check(settle(),"Initial preparation did not finish");
    check(repairable()&&core()->checkState()==Qt::Unchecked&&table->item(1,3)->text()=="Repair required",
          "The same-version Core repair is unavailable or preselected");
    check(status->text().contains("Select Core")&&!install->isVisible(),"Missing repair instruction");
    capture("core-repair");
    check(table->item(2,0)->checkState()==Qt::Checked,"GPU selection was lost");
    all->click();
    check(core()->checkState()==Qt::Unchecked,"Select all must not opt in to a repair");
    core()->setCheckState(Qt::Checked);
    download->click();
    check(settle()&&install->isVisible()&&install->isEnabled(),"Explicit preparation did not offer installation");
    capture("restart-and-install");
    const auto pending=Access::pending(dialog);
    check(pending.value("action")=="install"&&pending.value("selected").toArray()==QJsonArray{"core","gpu"},
          "Restart request differs from the explicit selection");
    QFile events(root+"/requests");
    check(events.open(QIODevice::ReadOnly)&&events.readAll()=="[\"gpu\"]\n[\"core\",\"gpu\"]\n",
          "Unexpected automatic preparation");
    core()->setCheckState(Qt::Unchecked);
    check(Access::pending(dialog).isEmpty()&&!install->isVisible(),"A changed selection reused the download");
    catalog("1.0");
    check(!repairable()&&!download->isEnabled(),"Repair survived a fresh current catalog");
    catalog("1.1");
    qputenv("PGN_TEST_CORE_REFUSAL","Installed Core differs from another catalogue.");
    download->click();
    check(settle()&&!repairable()&&!download->isEnabled(),"An unrelated error authorised a repair");
    return 0;
}
