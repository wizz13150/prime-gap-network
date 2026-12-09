#include "ui/difficulty_history_view.h"
#include "ui/render/horizon_workspace_style.h"
#include <QApplication>
#include <QTemporaryDir>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QThread>
#include <QPushButton>
#include <QWheelEvent>
#include <QMouseEvent>
#include <QDir>
#include <QLabel>
#include <QFontInfo>
#include <QJsonObject>
#include <cmath>
#include <tuple>
#include <iostream>
#define REQUIRE(x) do{if(!(x)){std::cerr<<"FAIL "<<__LINE__<<": "<<#x<<'\n';return 1;}}while(0)
static QString hash(int n){return QString::fromLatin1(QCryptographicHash::hash(QByteArray::number(n),QCryptographicHash::Sha256).toHex());}
static QJsonObject header(int n){QJsonObject object{{"hash",hash(n)},{"height",n},{"difficulty",n==128?QJsonValue():QJsonValue(double(n))},{"time",1793550000+n*60}};if(n)object.insert("previousblockhash",hash(n-1));return object;}
int main(int argc,char** argv){QApplication app(argc,argv);QTemporaryDir temp;REQUIRE(temp.isValid());using namespace pgn::wallet;using namespace pgn::ui;
 DifficultyHistoryStore store(temp.path()+"/history.sqlite");const CoreEpoch owner{12,"fixture-birth",1};const auto utc=QDateTime::fromString("2026-10-13T13:00:00.123Z",Qt::ISODateWithMs);const auto genesis=hash(0);
 for(int n=0;n<257;++n)REQUIRE(store.record(owner,genesis,hash(n),header(n),utc).isEmpty());ChainObservation anchor{owner,genesis,256,utc,false,hash(256)};REQUIRE(store.activate(anchor,anchor.tipHash).isEmpty());
 const DenseView bounds{0,512,0,512,{640,240},0};const auto cancel=std::make_shared<std::atomic_bool>(false);const auto initial=renderDifficultyHistory(store.file(),store.summary(genesis),bounds,cancel);
 REQUIRE(initial.complete&&initial.points==256&&initial.rowsRead==257&&!initial.image.isNull());
 REQUIRE(store.record(owner,genesis,hash(257),header(257),utc.addMSecs(1)).isEmpty());anchor.height=257;anchor.tipHash=hash(257);anchor.observedUtc=utc.addMSecs(1);REQUIRE(store.activate(anchor,anchor.tipHash).isEmpty());
 const auto extended=renderDifficultyHistory(store.file(),store.summary(genesis),bounds,cancel,&initial),oracle=renderDifficultyHistory(store.file(),store.summary(genesis),bounds,cancel);
 REQUIRE(extended.complete&&extended.incremental&&extended.rowsRead==1&&extended.points==257);REQUIRE(extended.image==oracle.image);
 auto fork=header(257);fork.insert("hash",hash(-257));fork.insert("difficulty",42.);REQUIRE(store.record(owner,genesis,hash(-257),fork,utc.addMSecs(2)).isEmpty());anchor.tipHash=hash(-257);anchor.observedUtc=utc.addMSecs(2);REQUIRE(store.activate(anchor,anchor.tipHash).isEmpty());
 const auto reorganized=renderDifficultyHistory(store.file(),store.summary(genesis),bounds,cancel,&extended),forkOracle=renderDifficultyHistory(store.file(),store.summary(genesis),bounds,cancel);
 REQUIRE(reorganized.complete&&!reorganized.incremental&&reorganized.image==forkOracle.image&&reorganized.points==257);
 cancel->store(true);REQUIRE(!renderDifficultyHistory(store.file(),store.summary(genesis),bounds,cancel).complete);cancel->store(false);
 auto invalid=bounds;invalid.maxX=invalid.minX;REQUIRE(!renderDifficultyHistory(store.file(),store.summary(genesis),invalid,cancel).complete);
 // The widget draws from a series held in memory: one archive read per new tip, none while the pointer moves.
 const auto series=readDifficultySeries(store.file(),store.summary(genesis));
 REQUIRE(series.complete&&series.points.size()==258&&series.rowsRead==258&&!series.incremental);
 REQUIRE(!series.points[128].present()&&series.points[127].value==127.&&series.points[257].value==42.&&series.points[200].time==1793550000+200*60);
 std::unique_ptr<QWidget> view(createDifficultyHistoryView(store.file()));view->resize(960,400);view->show();presentDifficultyHistory(view.get(),store.summary(genesis));QElapsedTimer wait;wait.start();
 view->setStyleSheet("QMainWindow,QWidget{background:#010b10;color:#c9eee7;}"+HorizonWorkspaceControlStyle());
 while(wait.elapsed()<5000&&view->property("pgn_wallet_difficulty_frame_points").toLongLong()!=257){app.processEvents();QThread::msleep(5);}
 REQUIRE(view->property("pgn_wallet_difficulty_frame_points").toLongLong()==257);REQUIRE(view->property("pgn_wallet_difficulty_points").toLongLong()==257);REQUIRE(view->property("pgn_wallet_difficulty_missing").toLongLong()==1);REQUIRE(view->property("pgn_wallet_difficulty_error").toString().isEmpty());
 REQUIRE(view->property("pgn_wallet_difficulty_axis_font_px").toInt()>=12);
 for(auto* label:view->findChildren<QLabel*>()){label->ensurePolished();REQUIRE(QFontInfo(label->font()).pixelSize()>=12);}
 view->findChild<QPushButton*>("pgn-wallet-difficulty-reset")->click();
 presentDifficultyHistoryError(view.get(),"fixture source failure");REQUIRE(view->property("pgn_wallet_difficulty_source_error").toString()=="fixture source failure");REQUIRE(view->property("pgn_wallet_difficulty_points").toLongLong()==257);
 presentDifficultyHistory(view.get(),{});REQUIRE(view->property("pgn_wallet_difficulty_points").toLongLong()==257);REQUIRE(view->property("pgn_wallet_difficulty_frame_points").toLongLong()==257);
 presentDifficultyHistory(view.get(),store.summary(genesis));REQUIRE(!view->property("pgn_wallet_difficulty_source_error").isValid());
 // Exercise the actual widget after resize, zoom and pan. Inspect rendered
 // frame pixels, the graduations and the exact value under the pointer.
 const QString output=argc>1?QString::fromLocal8Bit(argv[1]):QString{};
 if(!output.isEmpty())REQUIRE(QDir(output).exists());
 const auto ready=[&]{QElapsedTimer t;t.start();while(t.elapsed()<5000&&view->property("pgn_wallet_difficulty_loading").toBool()){app.processEvents();QThread::msleep(5);}app.processEvents();return !view->property("pgn_wallet_difficulty_loading").toBool();};
 const auto shownView=[&]{view->grab();return view->property("pgn_wallet_difficulty_view").toList();};
 const auto area=[&]{return view->property("pgn_wallet_difficulty_plot").toRectF();};
 const auto leave=[&]{QEvent event(QEvent::Leave);QApplication::sendEvent(view.get(),&event);};
 const auto hoverBlock=[&](double height){
  const auto v=shownView();const auto plot=area();
  const QPointF at(plot.left()+(height-v[0].toDouble())*plot.width()/(v[1].toDouble()-v[0].toDouble()),plot.center().y());
  QMouseEvent move(QEvent::MouseMove,at,view->mapToGlobal(at.toPoint()),Qt::NoButton,Qt::NoButton,Qt::NoModifier);QApplication::sendEvent(view.get(),&move);
  return view->property("pgn_wallet_difficulty_hover").toJsonObject();
 };
 const auto borders=[&](const QString& name){
  leave();const auto image=view->grab().toImage();const auto plot=area();
  const auto v=view->property("pgn_wallet_difficulty_view").toList(),xt=view->property("pgn_wallet_difficulty_x_ticks").toList(),yt=view->property("pgn_wallet_difficulty_y_ticks").toList();
  if(v.size()!=4||xt.size()<2||yt.size()<2)return false;
  // Graduations are round values inside the visible range, in increasing order.
  for(const auto& [ticks,low,high]:{std::tuple{xt,v[0].toDouble(),v[1].toDouble()},std::tuple{yt,v[2].toDouble(),v[3].toDouble()}}){
   double previous=low-1.;
   for(const auto& tick:ticks){if(tick.toDouble()<low-1e-9||tick.toDouble()>high+1e-9||tick.toDouble()<=previous)return false;previous=tick.toDouble();}
  }
  for(const auto& tick:xt)if(tick.toDouble()!=std::floor(tick.toDouble()))return false;
  const qreal ratio=image.devicePixelRatio();
  for(const auto point:{QPointF(plot.center().x(),plot.top()),QPointF(plot.center().x(),plot.bottom()),QPointF(plot.left(),plot.center().y()),QPointF(plot.right(),plot.center().y())}){
   if(image.pixelColor(qRound(point.x()*ratio),qRound(point.y()*ratio))!=QColor("#256573"))return false;
  }
  return output.isEmpty()||image.save(QDir(output).filePath(name+".png"));
 };
 for(const auto size:{QSize(640,260),QSize(960,400),QSize(1380,768)}){
  view->findChild<QPushButton*>("pgn-wallet-difficulty-reset")->click();
  view->resize(size);app.processEvents();REQUIRE(ready());REQUIRE(borders(QString("difficulty-%1-default").arg(size.width())));
  const auto full=shownView();
  REQUIRE(full[0].toDouble()==-.5&&full[1].toDouble()==257.5&&full[2].toDouble()==0.&&full[3].toDouble()>256.);
  const auto reads=view->property("pgn_wallet_difficulty_series_reads").toLongLong();
  // The exact value of the block under the pointer; a block without a value is never shown as zero.
  const auto exact=hoverBlock(200.);
  REQUIRE(exact["height"].toInt()==200&&exact["difficulty"].toString()=="200"&&exact["time"].toInteger()==1793550000+200*60);
  const auto absent=hoverBlock(128.);
  REQUIRE((absent["height"].toInt()==127||absent["height"].toInt()==129)&&absent["difficulty"].toString()!="0");
  if(!output.isEmpty()){hoverBlock(200.);REQUIRE(view->grab().save(QDir(output).filePath(QString("difficulty-%1-hover.png").arg(size.width()))));}
  const auto plot=area();const QPointF high(plot.left()+plot.width()*.8,plot.center().y());
  QWheelEvent zoom(high,view->mapToGlobal(high.toPoint()),QPoint(),QPoint(0,600),Qt::NoButton,Qt::NoModifier,Qt::NoScrollPhase,false);QApplication::sendEvent(view.get(),&zoom);
  REQUIRE(ready());REQUIRE(borders(QString("difficulty-%1-zoom").arg(size.width())));
  const auto zoomed=shownView();
  REQUIRE(zoomed[1].toDouble()-zoomed[0].toDouble()<200.&&zoomed[0].toDouble()>0.);
  // The difficulty axis follows what is visible: it no longer starts at zero.
  REQUIRE(zoomed[2].toDouble()>20.&&view->property("pgn_wallet_difficulty_frame_points").toLongLong()<257);
  const auto center=plot.center();
  QMouseEvent down(QEvent::MouseButtonPress,center,view->mapToGlobal(center.toPoint()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);QApplication::sendEvent(view.get(),&down);
  const auto moved=center+QPointF(37.5,-13.25);
  QMouseEvent move(QEvent::MouseMove,moved,view->mapToGlobal(moved.toPoint()),Qt::NoButton,Qt::LeftButton,Qt::NoModifier);QApplication::sendEvent(view.get(),&move);
  QMouseEvent up(QEvent::MouseButtonRelease,moved,view->mapToGlobal(moved.toPoint()),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);QApplication::sendEvent(view.get(),&up);
  REQUIRE(ready());REQUIRE(borders(QString("difficulty-%1-pan").arg(size.width())));
  const auto panned=shownView();
  REQUIRE(panned[0].toDouble()<zoomed[0].toDouble()&&std::abs((panned[1].toDouble()-panned[0].toDouble())-(zoomed[1].toDouble()-zoomed[0].toDouble()))<1e-6);
  REQUIRE(view->property("pgn_wallet_difficulty_series_reads").toLongLong()==reads);
  QMouseEvent twice(QEvent::MouseButtonDblClick,center,view->mapToGlobal(center.toPoint()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);QApplication::sendEvent(view.get(),&twice);
  REQUIRE(shownView()==full);
 }
 // A new block is appended to the series in memory: one read of one row.
 const auto before=view->property("pgn_wallet_difficulty_series_reads").toLongLong();
 auto next=header(258);next.insert("previousblockhash",hash(-257));
 REQUIRE(store.record(owner,genesis,hash(258),next,utc.addMSecs(3)).isEmpty());anchor.height=258;anchor.tipHash=hash(258);anchor.observedUtc=utc.addMSecs(3);REQUIRE(store.activate(anchor,anchor.tipHash).isEmpty());
 presentDifficultyHistory(view.get(),store.summary(genesis));wait.restart();
 while(wait.elapsed()<5000&&view->property("pgn_wallet_difficulty_frame_points").toLongLong()!=258){app.processEvents();QThread::msleep(5);view->grab();}
 REQUIRE(view->property("pgn_wallet_difficulty_frame_points").toLongLong()==258&&view->property("pgn_wallet_difficulty_incremental").toBool()&&view->property("pgn_wallet_difficulty_rows_read").toLongLong()==1);
 REQUIRE(view->property("pgn_wallet_difficulty_series_reads").toLongLong()==before+1);
 std::cout<<"PASS full 258-header raster, exact zero/absence, incremental/full pixel parity, reorg fallback, cancellation; widget drawn from memory with exact hover, readable axes, zoom/pan without archive reads; no live Core claim\n";
}
