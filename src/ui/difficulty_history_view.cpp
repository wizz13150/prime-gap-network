#include "ui/difficulty_history_view.h"
#include "storage/sqlite_read.h"
#include "ui/render/graph_view.h"
#include "ui/render/graph_border_ticks.h"
#include "ui/render/chart_bubble.h"
#include <QtConcurrent/QtConcurrentRun>
#include <QFutureWatcher>
#include <QWidget>
#include <QPainter>
#include <QFontMetrics>
#include <QElapsedTimer>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QPainterPath>
#include <QLocale>
#include <QJsonObject>
#include <QDateTime>
#include <memory>
#include <optional>
#include <QLabel>
#include <QPushButton>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QResizeEvent>
#include <algorithm>
#include <cmath>
#include <limits>
namespace pgn::ui {
DifficultyRaster renderDifficultyHistory(const QString& file,const pgn::wallet::DifficultySummary& summary,const DenseView& view,
 const std::shared_ptr<std::atomic_bool>& cancel,const DifficultyRaster* previous){
 DifficultyRaster result;result.genesis=summary.genesis;result.tipHash=summary.tipHash;result.height=summary.height;result.view=view;QElapsedTimer timer;timer.start();
 if(!summary.available){result.error="No verified header history received";return result;}
 if(view.pixels.width()<1||view.pixels.height()<1||!std::isfinite(view.minX)||!std::isfinite(view.maxX)||!std::isfinite(view.minY)||!std::isfinite(view.maxY)||
    !std::isfinite(view.maxX-view.minX)||!std::isfinite(view.maxY-view.minY)||view.maxX<=view.minX||view.maxY<=view.minY){result.error="Invalid difficulty viewport; previous complete raster retained";return result;}
 try{
  pgn::storage::ReadOnlyDatabase db(file);db.execute("BEGIN");qint64 cutoff=-1;DensePointLayer layer;
  if(previous&&previous->complete&&previous->genesis==summary.genesis&&previous->view==view&&previous->height<=summary.height){
   pgn::storage::ReadStatement ancestor(db.db,R"SQL(WITH RECURSIVE chain(hash,previous,height) AS (
    SELECT hash,previous,height FROM difficulty_headers WHERE genesis=?1 AND hash=?2
    UNION ALL SELECT p.hash,p.previous,p.height FROM chain c CROSS JOIN difficulty_headers p WHERE p.genesis=?1 AND p.hash=c.previous AND c.height>?3
   ) SELECT hash FROM chain WHERE height=?3)SQL");ancestor.text(1,summary.genesis);ancestor.text(2,summary.tipHash);ancestor.integer(3,previous->height);
   if(ancestor.step()==SQLITE_ROW&&ancestor.text(0)==previous->tipHash&&layer.resume(view,previous->image,std::size_t(previous->points))){cutoff=previous->height;result.incremental=true;}
  }
  if(!result.incremental)layer.begin(view);
  pgn::storage::ReadStatement rows(db.db,R"SQL(WITH RECURSIVE chain(hash,previous,height,difficulty) AS (
   SELECT hash,previous,height,difficulty FROM difficulty_headers WHERE genesis=?1 AND hash=?2 AND ancestry_complete=1
   UNION ALL SELECT p.hash,p.previous,p.height,p.difficulty FROM chain c CROSS JOIN difficulty_headers p WHERE p.genesis=?1 AND p.hash=c.previous AND c.height>?3+1
  ) SELECT height,difficulty FROM chain WHERE height>?3)SQL");rows.text(1,summary.genesis);rows.text(2,summary.tipHash);rows.integer(3,cutoff);
  std::vector<DensePoint> points;points.reserve(256);
  while(rows.step()==SQLITE_ROW){
   if(cancel&&cancel->load()){result.error="Cancelled for a newer view; previous complete raster retained";return result;}
   ++result.rowsRead;const auto text=rows.text(1);if(text.isEmpty())continue;
   bool ok=false;const double difficulty=text.toDouble(&ok);if(!ok||!std::isfinite(difficulty)||difficulty<0)throw std::runtime_error("Stored reported difficulty is invalid");
   points.push_back({double(sqlite3_column_int64(rows.value,0)),difficulty,qRgb(85,233,190)});
   if(points.size()==256){layer.append(points);points.clear();}
  }
  layer.append(points);layer.finish();result.image=layer.image();result.points=qint64(layer.visibleCount());
  if(cutoff<0&&view.minX<=0&&view.maxX>=double(summary.height)&&summary.minimum&&summary.maximum&&view.minY<=*summary.minimum&&view.maxY>=*summary.maximum&&result.points!=summary.points)throw std::runtime_error("Full history point count mismatch; no complete frame published");
  result.complete=true;db.execute("COMMIT");
 }catch(const std::exception& error){result.error=QString::fromUtf8(error.what());result.complete=false;}
 result.elapsedNs=timer.nsecsElapsed();return result;
}
namespace {
// Every block of the verified chain, drawn from memory.
//
// The archive is read once per new tip, in a worker thread, into a series the
// widget keeps. Zoom, pan and hover then work on that series alone: no SQLite
// read happens while the pointer moves.
class DifficultyView final:public QWidget{
public:
 explicit DifficultyView(QString file):file_(std::move(file)){
  setObjectName("pgn-wallet-difficulty-history");setMinimumHeight(240);setMouseTracking(true);
  setAccessibleName("Difficulty of every block");
  auto* layout=new QVBoxLayout(this);layout->setContentsMargins(0,0,0,0);
  auto* row=new QHBoxLayout;row->setContentsMargins(0,0,0,0);
  caption_=new QLabel(waitingText());caption_->setObjectName("pgn-wallet-difficulty-caption");caption_->setWordWrap(true);
  caption_->setStyleSheet(QString("color:#9fc4c4;font:%1px 'Segoe UI'").arg(TextPx));
  row->addWidget(caption_,1);
  reset_=new QPushButton("Show all blocks");reset_->setObjectName("pgn-wallet-difficulty-reset");
  reset_->setToolTip("Scroll to zoom around the pointer. Drag to move. Double-click to show every block again.");
  row->addWidget(reset_,0,Qt::AlignTop);
  header_=new QWidget(this);header_->setLayout(row);layout->addWidget(header_);layout->addStretch(1);
  connect(reset_,&QPushButton::clicked,this,[this]{showAll();});
  connect(&loader_,&QFutureWatcher<pgn::wallet::DifficultySeries>::finished,this,[this]{loaded();});
  setProperty("pgn_wallet_difficulty_axis_font_px",TextPx);
  setProperty("pgn_wallet_difficulty_series_reads",qint64(0));
 }
 ~DifficultyView()override{if(cancel_)cancel_->store(true);loader_.waitForFinished();}
 void sourceError(const QString& error){
  setProperty("pgn_wallet_difficulty_source_error",error);
  caption_->setText(QString("Difficulty could not be refreshed: %1. The last verified blocks stay shown.").arg(error));
 }
 void present(const pgn::wallet::DifficultySummary& summary){
  if(!summary.available){
   setProperty("pgn_wallet_difficulty_error",summary.error.isEmpty()?QString("History unavailable; original snapshot retained"):summary.error);
   caption_->setText(summary_.available?QString("Source unavailable. Showing the blocks read at %1.").arg(observedText()):waitingText());
   update();return;
  }
  const bool changed=summary_.tipHash!=summary.tipHash||summary_.genesis!=summary.genesis;summary_=summary;
  setProperty("pgn_wallet_difficulty_source_error",QVariant());
  setProperty("pgn_wallet_difficulty_points",summary.points);setProperty("pgn_wallet_difficulty_missing",summary.missing);
  setProperty("pgn_wallet_difficulty_tip",summary.tipHash);setProperty("pgn_wallet_difficulty_observed_utc",summary.observedUtc);
  caption_->setText(QString("Difficulty of every block · %1 blocks drawn%2 · chain height %3 · read %4")
   .arg(QLocale::c().toString(summary.points),
        summary.missing?QString(" · %1 without a difficulty").arg(QLocale::c().toString(summary.missing)):QString{},
        QLocale::c().toString(summary.height),observedText()));
  caption_->setToolTip("Headers read from your own node and kept on this computer.\nChain: "+summary.genesis+"\nTip: "+summary.tipHash);
  if(changed||!series_)load();
 }
protected:
 void paintEvent(QPaintEvent*)override{
  QPainter painter(this);
  const auto area=plot();
  painter.fillRect(area,surface());
  setProperty("pgn_wallet_difficulty_plot",area);
  if(!series_||series_->points.empty()||area.width()<16||area.height()<16){
   painter.setPen(QColor("#9fc4c4"));painter.setFont(ChartTextFont(TextPx+2));
   painter.drawText(area.adjusted(12,0,-12,0),Qt::AlignCenter|Qt::TextWordWrap,
    summary_.available&&summary_.points==0&&!property("pgn_wallet_difficulty_loading").toBool()
     ?QString("These blocks carry no difficulty yet.")
     :QString("No blocks to draw yet.\nThe graph fills in as soon as the node has read the first blocks. Nothing is invented."));
   painter.setPen(frame());painter.setBrush(Qt::NoBrush);painter.drawRect(area);
   return;
  }
  const auto v=visible(area);
  const auto mapX=[&](double height){return area.left()+(height-v.minX)*area.width()/(v.maxX-v.minX);};
  const auto mapY=[&](double value){return area.bottom()-(value-v.minY)*area.height()/(v.maxY-v.minY);};
  const QFont text=ChartTextFont(TextPx);painter.setFont(text);const QFontMetricsF metrics(text);

  // Round graduations inside the visible range; the frame itself is the range.
  QVariantList xValues,yValues;
  const double yStep=FrontierReadableNumericStep((v.maxY-v.minY)/std::clamp(int(area.height()/42.),2,10));
  const int yDecimals=std::clamp(int(std::ceil(-std::log10(yStep))),0,6);
  for(double value=std::ceil(v.minY/yStep)*yStep;value<=v.maxY+yStep*1e-9;value+=yStep){
   const double y=mapY(value);
   painter.setPen(grid());painter.drawLine(QPointF(area.left(),y),QPointF(area.right(),y));
   painter.setPen(QColor("#9fc4c4"));
   painter.drawText(QRectF(0,y-10,area.left()-8,20),Qt::AlignRight|Qt::AlignVCenter,QString::number(value,'f',yDecimals));
   yValues.append(value);
  }
  const double widest=metrics.horizontalAdvance(QLocale::c().toString(qint64(std::max(1.,v.maxX))))+24.;
  const double xStep=std::max(1.,FrontierNiceNumericStep((v.maxX-v.minX)/std::max(2.,std::floor(area.width()/widest))));
  for(double value=std::ceil(std::max(0.,v.minX)/xStep)*xStep;value<=v.maxX;value+=xStep){
   const double x=mapX(value);
   painter.setPen(grid());painter.drawLine(QPointF(x,area.top()),QPointF(x,area.bottom()));
   painter.setPen(QColor("#9fc4c4"));
   painter.drawText(QRectF(x-widest/2.,area.bottom()+6,widest,18),Qt::AlignCenter,QLocale::c().toString(qint64(value)));
   xValues.append(value);
  }
  painter.setPen(QColor("#6f9296"));
  painter.drawText(QRectF(area.left(),area.bottom()+24,area.width(),18),Qt::AlignCenter,"Block height");
  painter.save();painter.translate(14,area.center().y());painter.rotate(-90);
  painter.drawText(QRectF(-area.height()/2.,-9,area.height(),18),Qt::AlignCenter,"Difficulty (merit)");painter.restore();

  // The cloud: one footprint per block, at the screen's own pixel density.
  const qreal ratio=devicePixelRatioF();
  DenseView dense{v.minX,v.maxX,v.minY,v.maxY,(area.size()*ratio).toSize(),std::uint64_t(seriesRevision_)};
  if(!cloud_.matches(dense))rasterize(dense);
  cloud_.paint(painter,area);
  const qint64 first=std::max<qint64>(0,qint64(std::ceil(v.minX))),last=std::min<qint64>(series_->height(),qint64(std::floor(v.maxX)));
  const qint64 shown=std::max<qint64>(0,last-first+1);
  if(shown>0&&shown<=qint64(area.width()/7.)){
   // Few enough to tell apart: each block is a round dot on a stepped line.
   painter.save();painter.setClipRect(area.adjusted(-4,-4,4,4));painter.setRenderHint(QPainter::Antialiasing);
   QPainterPath steps;bool open=false;double previousY=0;
   for(qint64 height=first;height<=last;++height){
    const auto& point=series_->points[std::size_t(height)];
    if(!point.present()){open=false;continue;}
    const QPointF at(mapX(double(height)),mapY(point.value));
    if(open){steps.lineTo(at.x(),previousY);steps.lineTo(at);}else steps.moveTo(at);
    open=true;previousY=at.y();
   }
   auto line=difficultyColor();line.setAlphaF(.5);painter.setPen(QPen(line,1));painter.setBrush(Qt::NoBrush);painter.drawPath(steps);
   painter.setPen(Qt::NoPen);painter.setBrush(difficultyColor());
   for(qint64 height=first;height<=last;++height){
    const auto& point=series_->points[std::size_t(height)];
    if(point.present())painter.drawEllipse(QPointF(mapX(double(height)),mapY(point.value)),2.6,2.6);
   }
   painter.restore();
  }
  painter.setRenderHint(QPainter::Antialiasing,false);
  painter.setPen(frame());painter.setBrush(Qt::NoBrush);painter.drawRect(area);

  setProperty("pgn_wallet_difficulty_x_ticks",xValues);setProperty("pgn_wallet_difficulty_y_ticks",yValues);
  setProperty("pgn_wallet_difficulty_view",QVariantList{v.minX,v.maxX,v.minY,v.maxY});
  setProperty("pgn_wallet_difficulty_frame_points",qint64(cloud_.visibleCount()));

  if(hover_&&*hover_>=first&&*hover_<=last){
   const auto& point=series_->points[std::size_t(*hover_)];
   const QPointF at(mapX(double(*hover_)),mapY(point.value));
   painter.setRenderHint(QPainter::Antialiasing);
   painter.setPen(QPen(QColor("#9fc4c4"),1,Qt::DashLine));painter.drawLine(QPointF(at.x(),area.top()),QPointF(at.x(),area.bottom()));
   painter.setPen(QPen(difficultyColor(),2));painter.setBrush(surface());painter.drawEllipse(at,4.5,4.5);
   std::vector<ChartBubbleRow> rows{{"Difficulty",exactText(point),difficultyColor()}};
   if(point.meritQ16>=0)rows.push_back({"Exact target",QString("%1 / 65536").arg(point.meritQ16)});
   if(point.time>=0)rows.push_back({"Block time",QLocale::c().toString(QDateTime::fromSecsSinceEpoch(point.time),"d MMM yyyy HH:mm:ss")});
   PaintChartBubble(painter,QRectF(rect()).adjusted(4,4,-4,-4),at,QString("Block %1").arg(QLocale::c().toString(*hover_)),rows);
  }
 }
 void resizeEvent(QResizeEvent* event)override{QWidget::resizeEvent(event);update();}
 void mousePressEvent(QMouseEvent* event)override{
  if(event->button()==Qt::LeftButton&&plot().contains(event->position())&&series_){
   drag_=true;dragFrom_=event->position();dragRange_=range();setCursor(Qt::ClosedHandCursor);clearHover();event->accept();return;
  }
  QWidget::mousePressEvent(event);
 }
 void mouseReleaseEvent(QMouseEvent* event)override{
  if(drag_&&event->button()==Qt::LeftButton){drag_=false;unsetCursor();event->accept();return;}
  QWidget::mouseReleaseEvent(event);
 }
 void mouseDoubleClickEvent(QMouseEvent* event)override{if(plot().contains(event->position()))showAll();else QWidget::mouseDoubleClickEvent(event);}
 void mouseMoveEvent(QMouseEvent* event)override{
  const auto area=plot();
  if(drag_){
   const double shift=(event->position().x()-dragFrom_.x())*(dragRange_.second-dragRange_.first)/std::max(1.,area.width());
   setRange(dragRange_.first-shift,dragRange_.second-shift);event->accept();return;
  }
  if(!series_||!area.contains(event->position())){clearHover();return;}
  const auto [low,high]=range();
  const double at=low+(event->position().x()-area.left())*(high-low)/area.width();
  // Nearest block that has a difficulty: an absent block is never shown as zero.
  const qint64 centre=std::clamp<qint64>(qint64(std::llround(at)),0,series_->height());
  std::optional<qint64> found;
  for(qint64 offset=0;offset<=series_->height()&&!found;++offset){
   for(const qint64 candidate:{centre-offset,centre+offset})
    if(candidate>=0&&candidate<=series_->height()&&series_->points[std::size_t(candidate)].present()){found=candidate;break;}
  }
  if(!found||double(*found)<low||double(*found)>high){clearHover();return;}
  if(hover_==found)return;
  hover_=found;const auto& point=series_->points[std::size_t(*found)];
  QJsonObject observation{{"height",*found},{"difficulty",exactText(point)}};
  if(point.meritQ16>=0)observation.insert("merit_target_q16",point.meritQ16);
  if(point.time>=0)observation.insert("time",point.time);
  setProperty("pgn_wallet_difficulty_hover",observation);update();
 }
 void leaveEvent(QEvent* event)override{clearHover();QWidget::leaveEvent(event);}
 void wheelEvent(QWheelEvent* event)override{
  const auto area=plot();
  if(!area.contains(event->position())||!series_){QWidget::wheelEvent(event);return;}
  const double steps=event->pixelDelta().isNull()?event->angleDelta().y()/120.:event->pixelDelta().y()/50.;
  const auto [low,high]=range();
  const double scale=std::exp(std::clamp(-steps*.35,-2.,2.)),at=low+(event->position().x()-area.left())*(high-low)/area.width();
  setRange(at+(low-at)*scale,at+(high-at)*scale);clearHover();event->accept();
 }
private:
 static constexpr int TextPx=12;
 struct Visible{double minX,maxX,minY,maxY;};
 static QColor surface(){return QColor("#061b22");}
 static QColor grid(){return QColor("#12343d");}
 static QColor frame(){return QColor("#256573");}
 static QColor difficultyColor(){return QColor("#ffd166");}
 static QString waitingText(){return "Difficulty of every block · waiting for the node's first blocks";}
 QString observedText()const{return QLocale::c().toString(summary_.observedUtc.toLocalTime(),"d MMM HH:mm:ss");}
 static QString exactText(const pgn::wallet::DifficultyPoint& point){
  // A merit target is a whole number of 65536ths: six decimals show it without rounding it away.
  return point.meritQ16>=0?QString::number(double(point.meritQ16)/65536.,'f',6):QString::number(point.value,'g',12);
 }
 QRectF plot()const{
  const double top=header_->geometry().bottom()+10.;
  return {66.,top,double(std::max(1,width()-66-18)),std::max(1.,height()-top-46.)};
 }
 std::pair<double,double> fullRange()const{
  const double last=series_?double(series_->height()):1.;
  // Half a block of air on each side, so the first and the last block are not on the frame.
  return {-.5,std::max(.5,last+.5)};
 }
 std::pair<double,double> range()const{return custom_?*custom_:fullRange();}
 void setRange(double low,double high){
  const auto [fullLow,fullHigh]=fullRange();
  const double span=std::clamp(high-low,std::min(4.,fullHigh-fullLow),fullHigh-fullLow);
  if(span>=fullHigh-fullLow){custom_.reset();update();return;}
  low=std::clamp(low,fullLow,fullHigh-span);custom_=std::pair{low,low+span};update();
 }
 void showAll(){custom_.reset();clearHover();update();}
 // The difficulty axis fits what is on screen, with air above and below; it does not start at zero.
 Visible visible(const QRectF&)const{
  const auto [low,high]=range();
  const qint64 first=std::max<qint64>(0,qint64(std::ceil(low))),last=std::min<qint64>(series_->height(),qint64(std::floor(high)));
  double minimum=std::numeric_limits<double>::infinity(),maximum=-minimum;
  for(qint64 height=first;height<=last;++height){
   const auto& point=series_->points[std::size_t(height)];
   if(point.present()){minimum=std::min(minimum,point.value);maximum=std::max(maximum,point.value);}
  }
  if(!(minimum<=maximum)){minimum=summary_.minimum.value_or(0.);maximum=summary_.maximum.value_or(1.);}
  const double padding=std::max((maximum-minimum)*.08,std::max(std::abs(maximum),1.)*.002);
  return {low,high,std::max(0.,minimum-padding),maximum+padding};
 }
 void rasterize(const DenseView& dense){
  cloud_.begin(dense);
  const qint64 first=std::max<qint64>(0,qint64(std::ceil(dense.minX))),last=std::min<qint64>(series_->height(),qint64(std::floor(dense.maxX)));
  std::vector<DensePoint> batch;batch.reserve(4096);const QRgb colour=difficultyColor().rgb();
  for(qint64 height=first;height<=last;++height){
   const auto& point=series_->points[std::size_t(height)];
   if(!point.present())continue;
   batch.push_back({double(height),point.value,colour});
   if(batch.size()==4096){cloud_.append(batch);batch.clear();}
  }
  cloud_.append(batch);cloud_.finish();
 }
 void clearHover(){
  if(!hover_)return;
  hover_.reset();setProperty("pgn_wallet_difficulty_hover",QJsonObject{});update();
 }
 void load(){
  if(loader_.isRunning()){reload_=true;if(cancel_)cancel_->store(true);return;}
  cancel_=std::make_shared<std::atomic_bool>(false);setProperty("pgn_wallet_difficulty_loading",true);
  setProperty("pgn_wallet_difficulty_series_reads",property("pgn_wallet_difficulty_series_reads").toLongLong()+1);
  loader_.setFuture(QtConcurrent::run([file=file_,summary=summary_,cancel=cancel_,previous=series_]{
   return pgn::wallet::readDifficultySeries(file,summary,cancel,previous.get());
  }));
 }
 void loaded(){
  auto result=loader_.result();
  if(reload_){reload_=false;load();return;}
  setProperty("pgn_wallet_difficulty_loading",false);
  setProperty("pgn_wallet_difficulty_error",result.error);
  if(result.complete){
   setProperty("pgn_wallet_difficulty_rows_read",result.rowsRead);setProperty("pgn_wallet_difficulty_incremental",result.incremental);
   series_=std::make_shared<const pgn::wallet::DifficultySeries>(std::move(result));++seriesRevision_;
   // A shorter chain (a branch change) cannot keep a view past its end.
   if(custom_)setRange(custom_->first,custom_->second);
   clearHover();
  }
  update();
 }
 QString file_;QLabel* caption_{};QPushButton* reset_{};QWidget* header_{};
 pgn::wallet::DifficultySummary summary_;
 std::shared_ptr<const pgn::wallet::DifficultySeries> series_;quint64 seriesRevision_{};
 QFutureWatcher<pgn::wallet::DifficultySeries> loader_;std::shared_ptr<std::atomic_bool> cancel_;bool reload_{};
 std::optional<std::pair<double,double>> custom_;std::pair<double,double> dragRange_{};
 std::optional<qint64> hover_;DensePointLayer cloud_;
 QPointF dragFrom_;bool drag_{};
};
}
QWidget* createDifficultyHistoryView(const QString& file){return new DifficultyView(file);}
void presentDifficultyHistory(QWidget* widget,const pgn::wallet::DifficultySummary& summary){if(auto* view=dynamic_cast<DifficultyView*>(widget))view->present(summary);}
void presentDifficultyHistoryError(QWidget* widget,const QString& error){if(auto* view=dynamic_cast<DifficultyView*>(widget))view->sourceError(error);}
}
