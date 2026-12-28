// Real checks and callbacks. The process, screen, operator and clock are fixtures.
#include "engine/runtime_host/mining_card_identity.h"
using pgn::isCudaMiningCardIdentity;
#include "app/horizon_update_selector.h"
#include "ui/public_profile_store.h"
#include <QSaveFile>
#include <QTemporaryDir>
#include <QSemaphore>
#include <QTimer>
#include <QUuid>
#include <cmath>
#include <iostream>

QString updateState;
namespace pgn::update {
QString updateStateDirectory(const QString &){return updateState;}
//@update
}
struct Button {
 QString caption;
 bool enabled=false,hidden=false;
 void setText(QString s){caption=s;}
 void setEnabled(bool b){enabled=b;}
 void show(){hidden=false;}
 void hide(){hidden=true;}
};
struct Dialog {
 Button download,activate;
 Button *prepare_=&download,*install_=&activate;
 struct {QString genesisHash;} context_;
 struct {QJsonObject context;} deployment_;
 QString status;
 void setStatus(QString s){status=s;}
 bool recoveryNeeded_=false,busy_=false,installStarted_=false,localBusy_=false;
 bool updateRestartRequired(){return false;}
 QStringList selected(){return {"ui"};}
 void updateRecovery(){
   //@dialog
 }
};
struct QMessageBox{
 enum Icon{Information,Ok};
 static inline QString title,text;
 QMessageBox(Icon,QString a,QString b,Icon,QObject*){title=a;text=b;}
 void setObjectName(QString){}
 void setAttribute(Qt::WidgetAttribute){}
 void setModal(bool){}
 void show(){delete this;}
};
void notice(){
 QObject window;
 QString installedGenesis(64,'5');
 //@notice
}
QJsonArray recovery(const QJsonArray& attempts){
 const QString base=updateState+"/installation";
 if(!QDir().mkpath(base))throw std::runtime_error("temp");
 QJsonArray result;
 for(auto entry:attempts){
   QFile file(base+"/transaction.json");
   if(!file.open(QIODevice::WriteOnly))throw std::runtime_error("write");
   file.write(QJsonDocument(entry.toObject()).toJson());
   file.close();
   Dialog d;
   d.context_.genesisHash=QString(64,'5');
   d.updateRecovery();
   QMessageBox::text.clear();QMessageBox::title.clear();
   notice();
   result.append(QJsonObject{{"button",d.download.caption},{"enabled",d.download.enabled},
    {"hidden",d.activate.hidden},{"status",d.status},{"title",QMessageBox::title},{"text",QMessageBox::text}});
 }
 return result;
}

#include "ui/position_formats.h"
#include "booking/decimal_range.cpp"
namespace pgn::ui {
//@binding
//@staged
QJsonArray refreshLease(const QJsonArray& pages){
 QJsonArray result;
 const QString id(64,'c');
 for(auto page:pages){
   const auto value=page.toObject();
   QJsonObject fields;
   const auto field=[&](QString key,QString text){fields.insert(key,text);};
   //@leases
   //@range
   }
   result.append(fields);
 }
 return result;
}
}

struct Clock{
 qint64 value=0;
 bool isValid()const{return true;}
 void start(){}
 qint64 elapsed()const{return value;}
};
struct FrontierResourceDevice{
 QString deviceId;
 std::optional<double> utilizationPercent,powerWatts,temperatureC,smClockMhz,memoryClockMhz;
};
struct Canvas:QObject{
 bool visible=true;
 struct {QList<FrontierResourceDevice> devices;} m_resourceTelemetry;
 QList<FrontierResourceDevice> m_resourceInventoryDevices;
 Clock m_liveValueClock;
 QHash<QString,qint64> m_liveValueStampMs;
 QTimer *m_liveValueExpiry=nullptr;
 bool resourceSampleFresh(){return true;}
 bool isVisible(){return visible;}
 Canvas* window(){return this;}
 bool isMinimized(){return false;}
 void update(){}
 //@live
};
namespace pgn::ui {
template<class... Values>bool presentLiveResourceValues(Canvas* w,Values... values){
 return w->patchResourceLiveValues(values...);
}
}
struct Pipe{QByteArray data;QByteArray readAllStandardOutput(){return std::exchange(data,{});}};
struct Sampler{
 Canvas screen;
 Canvas *m_canvas=&screen;
 Pipe pipe;
 Pipe* m_process=nullptr;
 Clock m_clock;
 QByteArray m_buffer;
 int m_failures=0,presented=0;
 qint64 m_retryAfterMs=0,m_lastUsableMs=0;
 std::function<void()> m_presented=[this]{++presented;};
 void start(){m_process=&pipe;m_lastUsableMs=m_clock.elapsed();}
 void stop(){m_process=nullptr;m_buffer.clear();}
 QJsonArray replay(QString id,const QJsonArray& trace){
  screen.m_resourceInventoryDevices.append(FrontierResourceDevice{id,10});
  screen.m_resourceTelemetry.devices=screen.m_resourceInventoryDevices;
  QJsonArray result;
  for(const auto& item:trace){
    auto event=item.toObject();
    screen.visible=event["visible"].toBool(true);
    screen.m_liveValueClock.value=m_clock.value=event["elapsed"].toInt();
    tick();
    if(m_process&&event.contains("fields")){
       pipe.data=id.toLatin1()+", "+event["fields"].toString().toLatin1()+"\n";
       consume();
    }
    screen.expireLiveResourceValues();
    auto& d=screen.m_resourceTelemetry.devices.front();
    result.append(QJsonObject{{"live",m_process!=nullptr},{"count",presented},{"util",d.utilizationPercent.value_or(-1)},
      {"power",d.powerWatts.value_or(-1)},{"failures",m_failures}});
  }
  return result;
 }
 //@tick
};

namespace social {
bool hexField(QString s,int n){return s.size()==n && s.contains(QRegularExpression("^[0-9a-f]+$"));}
}
// Settings and selection are real. Private storage and signer are inert.
//@portable
 QString vault(QString name)const{return storage_.filePath(name+".fixture");}
 bool available()const{return true;}
 void run(QString command,const QString& slot,QByteArray input,Reply done){
    if(command=="--profile-import"&&input.endsWith("PGN-PROFILE-1-Test\n")){
      QFile placeholder(vault(slot));
      if(!placeholder.open(QIODevice::WriteOnly))throw std::runtime_error("profile");
      placeholder.close();
      done("0014"+QByteArray(40,'a'),{});
    }else if(command=="--profile-export"&&QFileInfo::exists(vault(slot))){
      done("PGN-PROFILE-1-Test",{});
    }else throw std::runtime_error("unexpected profile operation");
 }
};
QJsonArray profiles(){
 QJsonArray results;
 const QString genesis(64,'a');
 for(QString slot:{"one","two"}){
   auto path=updateState+"/"+slot;
   for(QString version:{"58","62","63"}){
     PortableSocialProfile profile(genesis,path+"/"+version,path,nullptr);
     QSettings settings(path+"/public.ini",QSettings::IniFormat);
     if(version=="58"){
       profile.createOrImport("PGN-PROFILE-1-Test",[](auto,QString error){if(!error.isEmpty())throw std::runtime_error("import");});
       if(!pgn::ui::savePublicProfileDraft(settings,"Example")||!pgn::ui::confirmSavedSocialProfile(settings,"Example"))
          throw std::runtime_error("public");
     }
     bool exported=false;
     profile.copyCode([&](auto v,QString error){exported=error.isEmpty()&&v=="PGN-PROFILE-1-Test";});
     results.append(QJsonObject{{"version",version},{"binding",profile.binding()},{"public",pgn::ui::confirmedSocialProfileName(settings)},{"exported",exported}});
   }
 }
 return results;
}
int main(int argc,char** argv){
 QCoreApplication app(argc,argv);
 QTemporaryDir tmp;
 if(!tmp.isValid())return 2;
 updateState=tmp.path();
 QSettings::setDefaultFormat(QSettings::IniFormat);
 QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,updateState);
 app.setOrganizationName("Isolated");
 app.setApplicationName("M15");
 std::string input;
 std::getline(std::cin,input);
 auto conf=QJsonDocument::fromJson(QByteArray::fromStdString(input)).object();
 QJsonArray result;
 if(conf.contains("attempts"))result=recovery(conf["attempts"].toArray());
 else if(conf.contains("pages"))result=pgn::ui::refreshLease(conf["pages"].toArray());
 else if(conf.contains("versions"))result=profiles();
 else if(conf.contains("trace"))result=Sampler{}.replay(conf["id"].toString(),conf["trace"].toArray());
 else return 3;
 std::cout<<QJsonDocument(result).toJson(QJsonDocument::Compact).toStdString()<<std::endl;
}
