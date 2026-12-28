#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonDocument>
#include <QUrl>
#include <QVariant>
#include <functional>
#include <iostream>

struct Surface : QObject {
 bool ready_=false;
 std::function<void()> timer;
 int delay=0, suspendCalls=0;
 void suspend(){++suspendCalls;}
 struct QTimer{
    static void singleShot(int ms,Surface* self,std::function<void()> fn){
       self->timer=fn; self->delay=ms;
    }
 };
 void setup(){
    //@timer
 }
 //@signals
 //@dispatch
 void dispatch(QString text){
    const QString source="pgn-audit://assets/network-animation.html";
    const QUrl entry_(source);
    std::function<void(QJsonObject)> message=[this](QJsonObject packet){observe(packet);};
    //@console
 }
};
struct View : QObject {
 struct Button{void setEnabled(bool){}};
 struct Label{
   QStringList errors;
   void setText(QString s){errors.append(s);}
 };
 // The Graph mode of tab 02 (16 Dec 2026), off here: this case is about the renderer.
 struct Toggle {void setEnabled(bool){} bool isChecked()const{return true;}};
 struct Series {void reset(){} void publish(const QJsonObject&){} void observe(const QString&,int){}};
 struct Impl {
   bool ready=false, warming=false, reset=true;
   Surface* surface;
   Button* previewButton;
   Label* status;
   QJsonObject last;
   QString hash;
   qint64 height=0;
   Series series;
   Toggle* animation=nullptr;
   bool graphShown()const{return animation&&!animation->isChecked();}
   void showGraph(){}
   void arrangeLine(const View&){}
 };
 Surface renderer;
 Label label;
 Button button;
 Toggle animation;
 Impl context;
 Impl* impl_=&context;
 std::function<void(const QJsonObject&)> onConfirmedActivity;
 int renders=0;
 bool visible=false;
 bool isVisible()const{return visible;}
 View(){
    impl_->surface=&renderer;impl_->previewButton=&button;impl_->status=&label;impl_->animation=&animation;
    //@connect
    renderer.setup();
 }
 void refresh(){
    if(!visible)return;
    ++renders;
    const QJsonObject view{{"state",QJsonObject{{"height",318},{"bestblockhash",QString(64,'a')}}}};
    auto& d=*impl_;
    auto* guard=this;
    const int jobs=2;
    //@height
    //@success
 }
 QJsonObject state()const{
    return {{"renderer",renderer.property("pgn_audit3d_error").toString()},
            {"animation",property("pgn_audit_animation_error").toString()},
            {"ready",renderer.property("pgn_audit3d_ready").toBool()},
            {"frame",renderer.property("pgn_audit3d_frame_ready").toBool()},
            {"height",property("pgn_audit_animation_height").toInt()},
            {"signals",QJsonArray::fromStringList(label.errors)},{"delay",renderer.delay},{"renders",renders}};
 }
};
int main(int argc,char** argv){
 QCoreApplication app(argc,argv);
 std::string input;std::getline(std::cin,input);
 auto scenario=QJsonDocument::fromJson(QByteArray::fromStdString(input)).object();
 View view;
 if(scenario["timeout"].toBool())view.renderer.timer();
 for(const auto& message:scenario["messages"].toArray())view.renderer.dispatch(message.toString());
 QJsonArray history;
 history.append(view.state());
 view.visible=true;
 view.renderer.dispatch("pgn-audit:{\"event\":\"ready\"}");
 view.renderer.dispatch("pgn-audit:{\"event\":\"ready\"}");
 view.renderer.dispatch("pgn-audit:{\"event\":\"presented\"}");
 history.append(view.state());
 std::cout<<QJsonDocument(history).toJson(QJsonDocument::Compact).toStdString()<<std::endl;
}
