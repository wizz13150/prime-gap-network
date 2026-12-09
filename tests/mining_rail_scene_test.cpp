// Ticket rail presentation and live scene: hero percentage, state pill, background
// durations and a readable track. Real widget, offscreen; no GPU, Core or network.
#include "ui/mining_ticket_progress.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QTimer>
#include <QVBoxLayout>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <cmath>
#include <iostream>
#include <stdexcept>
using namespace pgn::ui;
namespace {
int checks=0;
void require(bool yes,const char* message){++checks;if(!yes)throw std::runtime_error(message);}
QJsonObject searchFrame(){
 return {{"schema","PGN_HORIZON_MINING_VIEW_V1"},{"ticket_id",QString(64,'a')},{"title","Ticket 1496"},{"bits",68},
         {"target_merit",28.5},{"phase","Searching"},{"work_role","search"},
         {"positions_total","1800"},{"positions","900"},{"speed_rate",1e12},{"eta_rate",10.},
         {"ticket_search_elapsed_ns","192000000000"}};
}
QJsonObject cycleFrame(){
 const QJsonObject cycle{{"schema","PGN_MINING_CYCLE_VIEW_V1"},{"request_id",QString(64,'f')},{"ticket_number","1496"},
     {"search_positions","1800"},{"active_index",2},
     {"audits",QJsonArray{QJsonObject{{"state","committed"},{"positions","100"}},QJsonObject{{"state","committed"},{"positions","100"}}}}};
 auto frame=searchFrame();frame.insert("audit_service",QJsonObject{{"cycle",cycle}});return frame;
}
QImage paint(MiningTicketProgress& rail){
 QImage image(rail.size(),QImage::Format_ARGB32_Premultiplied);image.fill(QColor("#03151b"));rail.render(&image);return image;
}
QRectF area(const QJsonObject& layout,const char* key){
 const auto box=layout.value(key).toArray();
 return box.size()==4?QRectF(box[0].toDouble(),box[1].toDouble(),box[2].toDouble(),box[3].toDouble()):QRectF();
}
void heroRow(){
 MiningTicketProgress rail;rail.resize(1366,120);rail.present(cycleFrame());
 const auto image=paint(rail);
 const auto hero=rail.property("pgn_ticket_hero").toJsonObject();
 require(hero.value("percent")=="50.00%","The percentage is not the hero figure");
 require(hero.value("percent_px").toInt()>=18,"The hero percentage is not large");
 require(!hero.value("pill").toString().isEmpty(),"The state has no pill");
 const auto durations=hero.value("durations").toString().split('\n');
 require(durations.size()==2&&durations[0].startsWith("Cycle ETA")&&durations[1]=="Elapsed 00:03:12","Durations are not two background lines");
 const auto title=area(hero,"title_rect"),pill=area(hero,"pill_rect"),percent=area(hero,"percent_rect"),times=area(hero,"durations_rect");
 require(title.left()==16&&title.right()<pill.left()&&pill.right()<percent.left()&&percent.right()<times.left()&&times.right()<=rail.width(),
         "Title, pill, percentage and durations overlap or left their order");
 for(const auto& box:{title,pill,percent,times})require(box.top()>=95&&box.bottom()<=rail.height(),"A row element left the rail");
 const auto shown=rail.property("pgn_ticket_work_presentation").toJsonObject();
 require(shown.value("status").toString().contains("50.00%")&&shown.value("remaining").toString().contains("Elapsed 00:03:12"),
         "The reported status or durations changed with the layout");
 require(rail.property("pgn_ticket_progress_fraction").toDouble()==.5,"The layout changed measured progress");
 require(rail.height()==120,"The rail changed height");

 const auto track=rail.property("pgn_ticket_track").toJsonObject();
 require(track.value("height").toDouble()>=9,"The track is still a hairline");
 const auto slices=track.value("slices").toArray();
 require(slices.size()==3,"Cycle slices are missing");
 const QStringList names{"AUDIT 1","AUDIT 2","SEARCH"};
 double previousRight=0;
 for(int i=0;i<3;++i){
  const auto slice=slices[i].toObject();
  require(slice.value("name")==names[i]&&slice.value("label")==names[i],"A slice has no readable name");
  require(QColor(slice.value("color").toString()).isValid()&&slice.value("x").toDouble()>=previousRight,"Slices overlap or lost their colour");
  previousRight=slice.value("x").toDouble()+slice.value("width").toDouble();
 }
 require(slices[2].toObject().value("color")=="#69efc5","The search slice lost its colour");
 // The marker sits at the cycle position: two audit slices of 5%, then half of the search.
 const double cursor=track.value("cursor_x").toDouble(),expected=16+(rail.width()-32)*.55;
 require(std::abs(cursor-expected)<1.,"The cursor is not at the measured position");
 const auto bright=image.pixelColor(int(cursor),int(track.value("y").toDouble())-7);
 require(bright.red()>200&&bright.green()>230&&bright.blue()>200,"The cursor is not a bright bar above the track");

 // A narrow window keeps the hero figure and folds the background first.
 for(const int width:{420,640,900}){
  rail.resize(width,120);paint(rail);
  const auto narrow=rail.property("pgn_ticket_hero").toJsonObject();
  require(narrow.value("percent")=="50.00%","A narrow rail lost the percentage");
  QVector<QRectF> boxes;
  for(const auto* key:{"title_rect","pill_rect","percent_rect","durations_rect"})if(narrow.contains(key))boxes.append(area(narrow,key));
  for(int i=0;i<boxes.size();++i){
   require(boxes[i].left()>=0&&boxes[i].right()<=width,"A narrow rail pushed an element outside");
   for(int j=i+1;j<boxes.size();++j)require(!boxes[i].intersects(boxes[j]),"A narrow rail overlaps its row elements");
  }
  if(width==420)require(!narrow.contains("durations_rect"),"A narrow rail did not fold the durations first");
  const auto brief=rail.property("pgn_ticket_track").toJsonObject().value("slices").toArray();
  if(width==420)require(brief[0].toObject().value("label")=="A1","A narrow audit slice clipped its name instead of shortening it");
 }
}
void plainTask(){
 MiningTicketProgress rail;rail.resize(1100,120);rail.present(searchFrame());paint(rail);
 const auto hero=rail.property("pgn_ticket_hero").toJsonObject();
 const auto track=rail.property("pgn_ticket_track").toJsonObject();
 require(hero.value("percent")=="50.00%"&&hero.value("pill")=="Searching","A plain task has no hero row");
 require(track.value("slices").toArray().isEmpty()&&std::abs(track.value("cursor_x").toDouble()-550.)<1.,"A plain task has no cursor at its fraction");
 auto waiting=QJsonObject{{"schema","PGN_HORIZON_MINING_VIEW_V1"},{"phase","Waiting for a ticket"}};
 rail.present(waiting);paint(rail);
 const auto idle=rail.property("pgn_ticket_hero").toJsonObject();
 require(!idle.contains("percent")&&idle.value("pill")=="Waiting for a ticket","Waiting invented a percentage or lost its state");
 require(rail.property("pgn_ticket_track").toJsonObject().value("cursor_x").isNull(),"Waiting drew a cursor without a measurement");
}
void problemKeepsItsSentence(){
 MiningTicketProgress rail;rail.resize(1366,120);
 auto frame=searchFrame();frame.insert("phase","Needs attention");frame.insert("message","Gateway 503: no ticket available");
 rail.present(frame);paint(rail);
 const auto hero=rail.property("pgn_ticket_hero").toJsonObject();
 const auto shown=rail.property("pgn_ticket_work_presentation").toJsonObject();
 require(!hero.contains("percent")&&!hero.contains("pill"),"A problem was dressed as ordinary progress");
 require(shown.value("problem").toBool()&&!shown.value("status").toString().isEmpty()&&shown.value("remaining").toString().isEmpty(),
         "A problem lost its named sentence or kept a duration");
}
// The live scene: device cards above, the rail below, the flow overlay across both.
struct Scene {
 QWidget parent;QWidget* canvas{};MiningTicketProgress* rail{};
 Scene(){
  auto* layout=new QVBoxLayout(&parent);canvas=new QWidget;canvas->setFixedHeight(120);
  canvas->setProperty("pgn_managed_source_device","gpu");
  canvas->setProperty("pgn_card_layout",QJsonArray{QJsonObject{{"id","gpu"},{"visible",true},{"rect",QJsonArray{10,4,240,110}}}});
  rail=new MiningTicketProgress;layout->addWidget(canvas);layout->addWidget(rail);layout->addStretch();
  rail->bindSourceCanvas(canvas);parent.resize(1100,400);parent.show();QApplication::processEvents();
 }
 void paint(){QImage image(parent.size(),QImage::Format_ARGB32_Premultiplied);image.fill(QColor("#03151b"));parent.render(&image);}
 void run(int milliseconds){
  QElapsedTimer clock;clock.start();
  while(clock.elapsed()<milliseconds){paint();QEventLoop loop;QTimer::singleShot(10,&loop,&QEventLoop::quit);loop.exec();}
  paint();
 }
};
QJsonObject found(int n,double merit){
 return {{"lower_prime",QString::number(19983382423573504ULL)+QString::number(10000+n)},{"gap",1000+n*2},{"merit",QString::number(merit,'g',16)}};
}
void lensKeepsHalos(){
 Scene scene;
 scene.rail->present(searchFrame());
 auto frame=searchFrame();frame.insert("record_pairs",QJsonArray{found(1,30.),found(2,27.)});
 scene.rail->present(frame);
 // A notable gap changes colour inside the lens. Paint every frame of that passage.
 scene.run(700);
 const auto particles=scene.rail->property("pgn_ticket_flow_reaction_particles").toULongLong();
 const auto halos=scene.rail->property("pgn_ticket_flow_reaction_halos").toULongLong();
 require(scene.rail->property("pgn_ticket_flow_received").toULongLong()==2,"Fixture gaps did not enter the flow");
 require(particles>0,"Fixture never painted a gap inside the lens");
 require(halos==particles,"A gap lost its halo while the lens measured it");
}
void stopFreezesTheScene(){
 Scene scene;
 const auto rail=[&]{return scene.rail->property("pgn_ticket_rail_beat").toDouble();};
 const auto flow=[&]{return scene.rail->property("pgn_ticket_flow_beat").toDouble();};
 scene.rail->present(searchFrame());scene.run(400);
 const double railMoving=rail(),flowMoving=flow();
 require(railMoving>.2&&flowMoving>.2,"The scene does not move while work is searched");
 auto paused=searchFrame();paused.insert("phase","Paused");
 scene.rail->present(paused);scene.paint();
 const double railStopped=rail(),flowStopped=flow();
 require(railStopped>=railMoving&&flowStopped>=flowMoving,"Stopping the flow reset the scene to its first frame");
 require(!scene.rail->property("pgn_ticket_animation_active").toBool(),"Pause is not reflected in the live rail");
 scene.run(300);
 require(rail()==railStopped&&flow()==flowStopped,"A stopped scene kept moving");
 scene.rail->present(searchFrame());scene.paint();
 require(rail()-railStopped<.1&&flow()-flowStopped<.1,"Resuming jumped the scene forward by the time spent stopped");
 scene.run(200);
 require(rail()>railStopped+.1&&flow()>flowStopped+.1,"A resumed scene did not move again");
}
// The right-hand reports follow the chain: a block as soon as the report is in
// a block, green and leaving as soon as its audits pass. No staged delay.
void reportsBecomeBlocksAtOnce(){
 const QString request(64,'c'),ticket(64,'a');
 for(const bool straightToAudited:{false,true}){
  Scene scene;int stage=straightToAudited?2:0,reads=0;
  scene.rail->bindTicketLookup([&](const QString& id,auto done){
   ++reads;QJsonObject state;
   if(stage>=1)state.insert("reports",QJsonArray{QJsonObject{{"request_id",id},{"block",QString(64,'d')},{"report_root",QString(64,'e')}}});
   if(stage>=2)state.insert("audits",QJsonArray{QJsonObject{{"request_id",id},{"audited",true},{"details_root",QString(64,'9')}}});
   done(state,{});
  });
  const auto delivery=[&]{
   for(const auto& item:scene.rail->property("pgn_ticket_deliveries").toJsonArray())
    if(item.toObject().value("request_id")==request)return item.toObject();
   return QJsonObject{};
  };
  const auto token=[&]{
   for(const auto& item:scene.rail->property("pgn_ticket_work_tokens").toJsonArray())
    if(item.toObject().value("request_id")==request)return item.toObject();
   return QJsonObject{};
  };
  const auto until=[&](const char* key,int limit){
   QElapsedTimer waited;waited.start();
   while(waited.elapsed()<limit&&!delivery().value(key).toBool())scene.run(30);
   return waited.elapsed();
  };
  auto ready=searchFrame();ready.insert("request_id",request);ready.insert("phase","Report ready");
  scene.rail->present(searchFrame());scene.rail->present(ready);
  if(straightToAudited){
   // Inclusion and audits seen in the same reading: one reply starts everything.
   const auto waited=until("visual_started",4000);
   require(delivery().value("audited").toBool()&&delivery().value("block_shape").toBool()&&delivery().value("visual_started").toBool(),
           "An audited report did not turn into a leaving block");
   require(waited<1500&&reads==1,"An audited report waited for a staged delay or a second reading");
   continue;
  }
  scene.run(400);
  require(!token().isEmpty()&&token().value("morph").toDouble()==0.&&!delivery().value("block_shape").toBool(),
          "A report that is in no block is already drawn as a block");
  stage=1;
  auto waited=until("block_shape",4000);
  require(delivery().value("confirmed").toBool()&&delivery().value("block_shape").toBool(),"A report in a block stayed a rosette");
  require(waited<2500,"The block shape waited for more than the next chain reading");
  require(!delivery().value("audited").toBool()&&!delivery().value("visual_started").toBool(),"Inclusion in a block was shown as passed audits");
  scene.run(900);
  require(token().value("morph").toDouble()==1.&&token().value("report_included").toBool()&&!token().value("audited").toBool(),
          "The report in a block did not finish becoming a block");
  // A chain reading that no longer holds the report takes the block back.
  stage=0;
  {QElapsedTimer clock;clock.start();while(clock.elapsed()<4000&&delivery().value("block_shape").toBool())scene.run(30);}
  require(!delivery().value("block_shape").toBool()&&!delivery().value("confirmed").toBool(),"A report that left the chain kept its block");
  scene.paint();
  require(token().value("morph").toDouble()==0.,"A report that left the chain is still drawn as a block");
  stage=1;until("block_shape",4000);scene.run(900);
  require(token().value("morph").toDouble()==1.,"A report back in a block did not become a block again");
  stage=2;const int before=reads;
  waited=until("visual_started",4000);
  require(delivery().value("audited").toBool()&&delivery().value("visual_started").toBool(),"Passed audits did not turn the block green");
  require(waited<2500&&reads==before+1,"The green block waited for a staged delay or a second reading");
  scene.paint();
  require(token().value("audited").toBool()&&token().value("morph").toDouble()==1.,"The leaving block lost its shape");
 }
}
}
int main(int argc,char** argv){
 QApplication app(argc,argv);
 try{
  heroRow();plainTask();problemKeepsItsSentence();
  lensKeepsHalos();stopFreezesTheScene();reportsBecomeBlocksAtOnce();
 }catch(const std::exception& error){std::cerr<<"FAIL mining rail scene after "<<checks<<" checks: "<<error.what()<<"\n";return 1;}
 std::cout<<"PASS mining rail scene: "<<checks<<" checks\n";return 0;
}
