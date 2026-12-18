// Alex, 18 Dec 2026: « Les graduations de la difficulté sont superposées ». The network chart at the width
// of his capture (about 1 280 px) for 36 h wrote "17 Dec 03:0017 Dec 05:00...". This test draws the real
// chart at that size and checks every time label, placed as drawn, keeps at least 8 px from the next one.
// Before the fix the chart published no label boxes: the labels it drew were "dd MMM HH:mm" every 2 h,
// which this test rebuilds and finds overlapping.
#include "ui/network_series_chart.h"
#include "ui/render/chart_bubble.h"
#include <QApplication>
#include <QDateTime>
#include <QFontMetricsF>
#include <QImage>
#include <QJsonArray>
#include <QTimeZone>
#include <iostream>
#include <stdexcept>

static int checks=0;
static void require(bool value,const std::string& text){if(!value)throw std::runtime_error(text);++checks;}

int main(int argc,char** argv){
 QApplication app(argc,argv);
 using namespace pgn::ui;
 try{
  const qint64 t0=1797473400;  // 17 Dec 2026 02:10 UTC
  const qint64 span=36*3600;
  QJsonArray points;
  for(qint64 t=0,h=1;t<=span;t+=600,++h)points.append(QJsonObject{{"time",t0+t},{"height",h},{"hash",QString(64,char('a'+h%6))},
   {"gold_count",1},{"merit_target_q16",qint64(27.5*65536)},{"window_seconds",600},{"reported_positions","1000"},{"audited_positions","0"}});
  const QJsonObject snapshot{{"schema","PGN_NETWORK_METRICS_V1"},{"height",points.size()},{"bestblockhash",QString(64,'c')},
   {"points",points},{"median_time_past",t0+span},{"window_seconds",600},{"span_seconds",span}};
  for(const int width:{1280,900,640,1600}){
   NetworkSeriesChart chart;chart.resize(width,345);chart.setUtc(true);chart.setSnapshot(snapshot);
   QImage image(chart.size(),QImage::Format_ARGB32_Premultiplied);image.fill(Qt::black);chart.render(&image);
   if(width==1280&&argc>1)image.save(QString::fromLocal8Bit(argv[1]));
   const auto geometry=chart.property("pgn_network_chart_geometry").toJsonArray().at(0).toObject();
   // The time axis maps onto the bands' rectangle (the geometry's own x and width).
   require(geometry.contains("x")&&geometry.value("width").toDouble()>0,"No band geometry at "+std::to_string(width)+" px");
   const double left=geometry.value("x").toDouble(),bandWidth=geometry.value("width").toDouble();
   const auto stamps=chart.property("pgn_network_chart_time_ticks").toList();
   require(stamps.size()>=2,"Fewer than two time labels at "+std::to_string(width)+" px");
   auto boxes=chart.property("pgn_network_chart_time_labels").toJsonArray();
   if(boxes.isEmpty()){
    // The former chart: one width for every label, "dd MMM HH:mm" across a day change.
    const QFontMetricsF metrics(ChartTextFont(NetworkSeriesChart::TextPx));
    for(const auto& value:stamps){
     const double stamp=value.toDouble();
     const auto label=QDateTime::fromMSecsSinceEpoch(qRound64(stamp),QTimeZone::utc()).toString("dd MMM HH:mm");
     const double w=metrics.horizontalAdvance(label)+8.;
     const double x=left+(stamp-t0*1000.)*bandWidth/(span*1000.);
     boxes.append(QJsonObject{{"label",label},{"left",x-w/2.},{"width",w}});
    }
   }
   require(boxes.size()==stamps.size(),"Label boxes and ticks differ");
   int shortLabels=0;
   for(int i=0;i<boxes.size();++i){
    const auto box=boxes.at(i).toObject();
    require(box.value("left").toDouble()>=0.&&box.value("left").toDouble()+box.value("width").toDouble()<=width,
            "A label leaves the chart at "+std::to_string(width)+" px");
    if(box.value("label").toString().size()<=5)++shortLabels;
    if(i==0)continue;
    const auto previous=boxes.at(i-1).toObject();
    const double gap=box.value("left").toDouble()-(previous.value("left").toDouble()+previous.value("width").toDouble());
    require(gap>=8.,"Labels overlap at "+std::to_string(width)+" px: \""+previous.value("label").toString().toStdString()+"\" then \""+
                    box.value("label").toString().toStdString()+"\", gap "+std::to_string(gap)+" px");
   }
   // Short labels: the date only on the first label and at a change of day.
   require(shortLabels>=boxes.size()-3,"Labels repeat the date at "+std::to_string(width)+" px");
   if(width==1280){
    require(boxes.size()>=6,"Too few time labels at 1 280 px");
    bool day18=false;for(const auto& value:boxes)day18|=value.toObject().value("label").toString().startsWith("18 Dec");
    require(day18,"The change of day is not written");
    std::cout<<"1280 px:";for(const auto& value:boxes)std::cout<<" ["<<value.toObject().value("label").toString().toStdString()<<"]";std::cout<<"\n";
   }
  }
  std::cout<<"network chart time labels: "<<checks<<" checks passed\n";
  return 0;
 }catch(const std::exception& error){std::cerr<<"FAIL: "<<error.what()<<" (after "<<checks<<" checks)\n";return 1;}
}
