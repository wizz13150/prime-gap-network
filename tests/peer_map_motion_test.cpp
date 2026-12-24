// The map of peers between two readings (models 5A, 6A and 7A): only what Core's counters say moves.
#include "ui/peer_map_widget.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QProxyStyle>
#include <QThread>
#include <iostream>

using namespace pgn::ui;
static int failed=0;
static void check(bool ok,const char* what){if(!ok){++failed;std::cout<<"FAIL "<<what<<std::endl;}}
struct Quiet:QProxyStyle{static inline bool on=false;
 int styleHint(StyleHint h,const QStyleOption* o,const QWidget* w,QStyleHintReturn* d)const override{return h==SH_Widget_Animation_Duration?(on?0:200):QProxyStyle::styleHint(h,o,w,d);}};
// What a screen would hold: only the areas that are asked to be painted are painted.
struct Screen:QObject{QWidget* map;QImage image;explicit Screen(QWidget* m):map(m){}bool eventFilter(QObject*,QEvent* e)override{if(e->type()!=QEvent::Paint||drawing)return false;drawing=true;
  for(const auto& r:static_cast<QPaintEvent*>(e)->region()){QPainter p(&image);p.setCompositionMode(QPainter::CompositionMode_Source);p.fillRect(r,QColor("#04161b"));p.end();map->render(&image,r.topLeft(),r,QWidget::DrawChildren);}drawing=false;return false;}bool drawing{};};
static int farthest(const QImage& a,const QImage& b){int most=0;for(int y=0;y<a.height();++y)for(int x=0;x<a.width();++x){const auto s=a.pixel(x,y),t=b.pixel(x,y);most=std::max({most,std::abs(qRed(s)-qRed(t)),std::abs(qGreen(s)-qGreen(t)),std::abs(qBlue(s)-qBlue(t))});}return most;}
struct Paints:QObject{int count{};QRegion area;bool eventFilter(QObject*,QEvent* e)override{if(e->type()==QEvent::Paint){++count;area=static_cast<QPaintEvent*>(e)->region();}return false;}};
static QImage picture(QWidget& w,int scale=1){QImage image(w.size()*scale,QImage::Format_ARGB32_Premultiplied);image.setDevicePixelRatio(scale);image.fill(QColor("#04161b"));w.render(&image,{},{},QWidget::DrawChildren);return image;}
constexpr qint64 T0=1766580000;
static QJsonObject peer(qint64 id,bool inbound,bool light,double ping,qint64 since,qint64 work,qint64 blocks,qint64 height)
{
 return {{"id",id},{"addr","192.0.2.5:48933"},{"subver",light?"/PGN Light Miner:1/":"/PGN-Core:2026.11.23.34/"},{"inbound",inbound},{"conntime",T0-since},{"pingtime",ping},
  {"synced_blocks",light?-1:height},{"last_block",T0-900},{"bytesrecv",work+blocks+6000},{"bytessent",work+blocks+4000},
  {"bytesrecv_per_msg",QJsonObject{{"*other*",work},{"block",blocks},{"ping",600},{"tx",5400}}},{"bytessent_per_msg",QJsonObject{{"pgnwork",work},{"cmpctblock",blocks},{"inv",3400},{"pong",600}}}};
}
static void more(QJsonObject& p,bool received,const char* message,qint64 bytes)
{
 const QString total=received?"bytesrecv":"bytessent",kinds=total+"_per_msg";auto counts=p[kinds].toObject();
 counts[message]=counts[message].toInteger()+bytes;p[kinds]=counts;p[total]=p[total].toInteger()+bytes;
}

int main(int argc,char** argv)
{
 QApplication app(argc,argv);app.setStyle(new Quiet);
 const QString folder=argc>1?QString::fromLocal8Bit(argv[1]):QString();
 const auto pass=[&](int ms){QElapsedTimer t;t.start();while(t.elapsed()<ms){app.processEvents();QThread::msleep(1);}};
 const QSet<qint64> work{1,2,9};
 const auto facts=[&](const QJsonArray& rows){std::vector<PeerFacts> all;for(const auto& row:rows)all.push_back(peerFacts(row.toObject(),&work));return all;};
 QJsonArray rows{peer(4,true,true,.042,30000,900000,0,976),peer(9,true,false,.12,11520,400000,380000,976),peer(12,true,true,.018,9000,70000,0,976),
  peer(1,false,false,.023,90000,3000000,2000000,976),peer(2,false,false,.096,70000,500000,700000,976),peer(7,false,false,.24,43000,0,900000,970)};
 const auto change=[&](int at,auto&& edit){auto p=rows[at].toObject();edit(p);rows[at]=p;};
 qint64 now=T0;
 PeerMapWidget map;map.resize(700,400);map.setFocusPolicy(Qt::NoFocus);map.show();pass(30);
 const auto shoot=[&](const QString& name){if(!folder.isEmpty())picture(map,2).save(folder+'/'+name+".png");};
 const auto read=[&]{now+=5;map.setPeers(facts(rows),now,true);};

 read();check(!map.readingMotion().moving()&&!map.glideMotion().moving(),"the first reading moved");
 shoot("p0-repos");
 read();check(!map.readingMotion().moving(),"a reading with no exchange moved something");

 // 5A: one packet per kind and direction, and the true total.
 change(0,[](auto& p){more(p,true,"*other*",18000);});
 for(int i:{1,3,4})change(i,[](auto& p){more(p,false,"pgnwork",17000);});
 change(2,[](auto& p){more(p,true,"pong",64);more(p,false,"ping",64);});
 change(3,[](auto& p){more(p,true,"*other*",458000);});change(5,[](auto& p){more(p,false,"headers",310);});
 read();check(map.readingMotion().moving()&&map.movingPackets()==8,"eight exchanges are not eight packets");
 for(const int at:{420,900,1400}){map.readingMotion().hold(at);shoot(QString("p5-%1").arg(at));}
 map.readingMotion().finish();shoot("p5-fin");
 const auto rest=picture(map);map.setPeers(facts(rows),now);check(picture(map)==rest&&!map.readingMotion().moving(),"the same reading drawn again changed something");

 // The cost of a reading.
 Paints paints;map.installEventFilter(&paints);
 change(3,[](auto& p){more(p,true,"*other*",9000);});read();pass(60);
 const auto box=map.rect();check(paints.area.boundingRect().width()<box.width()*.75,"one packet painted the whole map");
 pass(1500);const int moved=paints.count;check(moved<=38,"more than 24 images a second");paints.count=0;pass(1000);check(paints.count==0,"painted at rest");
 for(int i:{0,1,2,3,4,5})change(i,[](auto& p){more(p,true,"*other*",9000);more(p,false,"pgnwork",9000);});
 read();map.readingMotion().hold(700);{QImage image(map.size(),QImage::Format_ARGB32_Premultiplied);QElapsedTimer t;t.start();for(int i=0;i<200;++i)map.render(&image);std::cout<<"packets: "<<moved<<" paints, "<<t.nsecsElapsed()/200/1000<<" us each"<<std::endl;}
 map.readingMotion().finish();

 // Small areas only, and yet the screen holds the same image as a map drawn whole, during the movement and after it.
 // (Up to 6 of 255: a translucent line rounds its colour once more on its way through a picture.)
 for(int i:{0,1,2,3,4,5})change(i,[](auto& p){more(p,true,"*other*",9000);more(p,false,"pgnwork",9000);});
 {read();pass(20);Screen screen(&map);screen.image=picture(map);map.installEventFilter(&screen);int most=0;
  for(int ms=60;ms<map.readingMs();ms+=84){map.readingMotion().hold(ms);pass(12);screen.drawing=true;const auto whole=picture(map);screen.drawing=false;const int far=farthest(screen.image,whole);most=std::max(most,far);if(far>6&&!folder.isEmpty()){screen.image.save(folder+"/trace-ecran.png");whole.save(folder+"/trace-entier.png");}}
  map.readingMotion().finish();pass(30);screen.drawing=true;const auto still=picture(map);const int left=farthest(screen.image,still);if(!folder.isEmpty()){screen.image.save(folder+"/fin-ecran.png");still.save(folder+"/fin-entier.png");}std::cout<<"small areas: farthest colour "<<most<<" during, "<<left<<" after"<<std::endl;
  check(most<=6&&left<=6,"a packet leaves a trace");map.removeEventFilter(&screen);}

 // 6A: a peer arrives, another one leaves; the others make room, except under the mouse.
 rows.append(peer(15,true,true,.065,2,900,0,976));
 read();check(map.readingMotion().moving()&&map.glideMotion().moving(),"a new peer did not arrive");
 for(const int at:{450,900,1450,2300,2850}){map.readingMotion().hold(at);map.glideMotion().hold(std::min(at,899));shoot(QString("p6-arrive-%1").arg(at));}
 map.readingMotion().finish();map.glideMotion().finish();
 {PeerMapWidget fresh;fresh.resize(map.size());fresh.setPeers(facts(rows),now,true);
  check(picture(fresh).copy(0,0,700,340)==picture(map).copy(0,0,700,340),"after an arrival the map is not the one of a first reading");}
 const auto under=map.peerCenter(4);
 {QMouseEvent move(QEvent::MouseMove,under,map.mapToGlobal(under),Qt::NoButton,Qt::NoButton,Qt::NoModifier);QApplication::sendEvent(&map,&move);}
 check(map.hoveredPeer()==4,"the mouse is on a peer");
 rows.removeAt(1);read();
 check(map.hoveredPeer()==4&&map.peerCenter(4)==under&&!map.glideMotion().moving(),"a peer slid away from under the mouse");
 for(const int at:{200,600,1200}){map.readingMotion().hold(at);shoot(QString("p6-depart-%1").arg(at));}
 {QEvent leave(QEvent::Leave);QApplication::sendEvent(&map,&leave);}
 check(map.glideMotion().moving(),"the peers did not take their place once the mouse left");
 map.glideMotion().hold(400);check(map.peerCenter(4)!=under,"nothing slid");map.glideMotion().finish();map.readingMotion().finish();

 // 7A: a new block. Peer 1 handed it over (its last_block moved); 2 was sent the data; 7 gets it later.
 change(2,[&](auto& p){p["synced_blocks"]=977;p["last_block"]=now+3;more(p,true,"block",458000);});
 change(3,[&](auto& p){p["synced_blocks"]=977;more(p,false,"cmpctblock",45000);});
 read();for(const int at:{400,1150,1500,2050}){map.readingMotion().hold(at);shoot(QString("p7-%1").arg(at));}
 map.readingMotion().finish();shoot("p7-fin");
 change(4,[&](auto& p){p["synced_blocks"]=977;});read();check(map.readingMotion().moving(),"a peer that has the block now gets its check");map.readingMotion().hold(150);shoot("p7-suite");map.readingMotion().finish();
 const auto checks=picture(map);for(int i=0;i<13;++i)read();check(picture(map)!=checks&&!map.readingMotion().moving(),"the checks of an old block stayed");

 // No comparison: after a pause, and with another run of Core.
 change(0,[](auto& p){more(p,true,"*other*",5000);});now+=600;read();check(!map.readingMotion().moving(),"moved after ten minutes away");
 for(int i=0;i<rows.size();++i)change(i,[](auto& p){p["conntime"]=p["conntime"].toInteger()+50;});read();check(!map.readingMotion().moving(),"another run of Core is a first reading");
 // Hidden or calm: the last image at once.
 change(0,[](auto& p){more(p,true,"*other*",5000);});map.hide();read();check(!map.readingMotion().moving(),"moved while hidden");map.show();pass(20);
 Quiet::on=true;change(0,[](auto& p){more(p,true,"*other*",5000);});rows.removeAt(1);read();check(!map.readingMotion().moving()&&!map.glideMotion().moving(),"moved although animations are off");Quiet::on=false;
 // The Core's bound: 256 peers that all speak at once.
 QJsonArray many;for(int i=0;i<256;++i)many.append(peer(i,i%3==0,i%5==0,.001*(1+i%700),4000+i,50000,100,970));
 rows=many;read();read();for(int i=0;i<256;++i)change(i,[&](auto& p){more(p,true,"*other*",5000+i);more(p,false,"pgnwork",5000);});
 read();check(map.movingPackets()==40,"a crowd moves too much");map.readingMotion().hold(700);shoot("p9-foule");
 {QImage image(map.size(),QImage::Format_ARGB32_Premultiplied);QElapsedTimer t;t.start();for(int i=0;i<50;++i)map.render(&image);std::cout<<"256 peers: "<<t.nsecsElapsed()/50/1000<<" us each"<<std::endl;}
 std::cout<<(failed?"FAILED peer map motion":"PASS peer map motion")<<std::endl;return failed?1:0;
}
