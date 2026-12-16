// R26. Two synthetic devices, both orderings. No sampler and no process.
#include "ui/mining_canvas.h"
#include "telemetry.h"
#include "mining/source_age.h"
#include <QApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QDir>
#include <QSettings>
#include <QImage>
#include <iostream>
#include <memory>

int main(int argc,char** argv){
    QApplication app(argc,argv);
    app.setOrganizationName("Isolated");
    app.setApplicationName("FreshCards");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,QDir::currentPath());
    if(argc!=2||app.platformName()!="offscreen"||QDir::currentPath()!=QDir::fromNativeSeparators(qEnvironmentVariable("PGN_HORIZON_HOME")))return 2;
    const auto mode=QString::fromLatin1(argv[1]);
    FrontierResourceTelemetrySnapshot sample;
    sample.valid=true;
    sample.observedUtc=QDateTime::currentDateTimeUtc();
    sample.sequence=sample.observedUtc.toMSecsSinceEpoch();
    sample.receivedMonotonicNs=pgn::mining::receiptMonotonicNs();
    FrontierResourceDevice one,two;
    one.kind=two.kind="GPU";
    one.deviceId="GPU-aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa";
    one.name="NVIDIA GeForce RTX 3090";
    two.deviceId="GPU-bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb";
    two.name="NVIDIA GeForce RTX 5090";
    if(mode=="first")sample.devices={one,two};
    else sample.devices={two,one};
    QSettings settings;
    if(!settings.allKeys().isEmpty())return 3;
    if(mode=="saved"){
        settings.setValue("frontier/device-card-collapsed-v3/"+one.deviceId,false);
        settings.sync();
    }
    std::unique_ptr<QWidget> canvas(pgn::ui::createMiningCanvas());
    pgn::ui::configureMiningDashboard(canvas.get());
    canvas->setProperty("pgn_card_layout_audit",true);
    canvas->resize(1760,128);
    pgn::ui::presentResources(canvas.get(),sample);
    canvas->show();
    app.processEvents();
    QImage surface(canvas->size(),QImage::Format_ARGB32_Premultiplied);
    surface.fill(Qt::transparent);
    canvas->render(&surface);
    const auto cards=canvas->property("pgn_card_layout").toJsonArray();
    const QJsonObject out{{"initial",canvas->property("fixture_expanded").toInt()},
        {"cards",cards},{"input",QJsonArray{sample.devices[0].deviceId,sample.devices[1].deviceId}}};
    std::cout<<QJsonDocument(out).toJson(QJsonDocument::Compact).constData()<<'\n';
}
