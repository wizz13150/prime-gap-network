#include "ui/mining_ticket_progress.h"
#include "engine/runtime_host/mining_card_identity.h"
#include "ui/mining_attention_status.h"
#include "ui/mining_cycle_progress.h"
#include "ui/audit_status_presentation.h"
#include "ui/gap_flow_motion.h"
#include "ui/position_formats.h"
#include "ui/ticket_flow_evidence.h"
#include "ui/render/gap_field.h"
#include "ui/report_visual.h"
#include <QPainter>
#include <QPainterPath>
#include <QRegion>
#include <QtMath>
#include <QImage>
#include <QJsonArray>
#include <QHash>
#include <QTableWidget>
#include <QToolTip>
#include <QHelpEvent>
#include <QRegularExpression>
#include <QStringList>
#include <cmath>
#include <utility>

namespace pgn::ui {
namespace {
constexpr int PrimaryWorkHeight=120, ConcurrentWorkRowHeight=24;
constexpr int StripHeight=88;  // the field and the track, without a word: the part the gaps fly over
// The field moves by a tenth of a pixel in this time. An arrival shakes it: it follows closer then.
constexpr int QuietFieldMs=120,ShakenFieldMs=60;
const QString chainSyncCaption=QStringLiteral("Waiting for chain synchronization");
QJsonObject legacyAuditScope(const QJsonObject& frame){
 if(frame.value("work_role")!="search"||frame.value("source_stale").toBool()||
    frame.value("phase")=="Waiting for connection"||frame.value("phase")=="Synchronizing")return {};
 const auto cycle=frame.value("audit_service").toObject().value("cycle").toObject();
 const auto request=cycle.value("request_id").toString();
 const auto ticket=frame.value("ticket_id").toString();
 if(cycle.value("schema")!="PGN_MINING_CYCLE_VIEW_V1"||cycle.contains("extra_audit_refs")||
    cycle.value("audits").toArray().size()!=2||request.isEmpty()||ticket.isEmpty()||frame.value("request_id")!=request)return {};
 return {{"request_id",request},{"ticket_id",ticket},{"extra_audit_ids",cycle.value("extra_audit_ids").toArray()}};
}
QJsonObject auditVerdictScope(const QJsonObject& frame){
 if(frame.value("source_stale").toBool()||frame.value("phase")=="Waiting for connection"||
    frame.value("phase")=="Synchronizing")return {};
 const auto legacy=legacyAuditScope(frame);
 const auto service=frame.value("audit_service").toObject();
 const auto cycle=service.value("cycle").toObject();
 if(cycle.isEmpty()&&frame.value("work_role")=="audit"){
  const auto preparation=service.value("preparation").toObject();
  return {{"stream",frame.value("stream_id")},{"device",frame.value("source_device")},
          {"ticket",frame.value("ticket_id")},{"active_audit",preparation.value("active_audit_id")},
          {"preparation_refs",preparation.value("audit_refs")}};
 }
 QJsonArray refs;
 for(const auto& row:cycle.value("audits").toArray())
  refs.append(row.toObject().value("audit_ref"));
 return {{"stream",frame.value("stream_id")},{"device",frame.value("source_device")},
         {"cycle",cycle.value("request_id")},{"ticket",frame.value("ticket_id")},
         {"regular",refs},{"extras",cycle.value("extra_audit_refs")},{"legacy",legacy}};
}
QJsonObject withLegacyAuditRefs(QJsonObject frame,const QJsonObject& snapshot){
 auto service=frame.value("audit_service").toObject();
 auto cycle=service.value("cycle").toObject();
 auto regular=cycle.value("audits").toArray();
 const auto refs=snapshot.value("regular_refs").toArray();
 for(qsizetype i=0;i<std::min(regular.size(),refs.size());++i){
  auto task=regular[i].toObject();
  if(task.value("state")=="committed")task.insert("audit_ref",refs[i]);
  regular[i]=task;
 }
 cycle.insert("audits",regular);
 cycle.insert("extra_audit_refs",snapshot.value("extra_refs"));
 service.insert("cycle",cycle);
 frame.insert("audit_service",service);
 return frame;
}
constexpr qint64 RosetteCollectMs = 2800;
constexpr qint64 RosetteMorphMs = 700;
constexpr qint64 RosetteHoldMs = 650;
constexpr qint64 RosetteExitMs = 1850;
constexpr double RosetteRestOffset = 8.;
constexpr qint64 RosetteValidationMs = RosetteMorphMs + RosetteHoldMs + RosetteExitMs;
// A report that is not yet audited is read again every second, within the
// global budget of one Core query per second, so the scene follows the chain.
constexpr qint64 LandingPollMs = 1000;
QString auditWord(const CycleSlice& slice,const QString& state,bool atWork){
 return state=="passed"?QStringLiteral("Passed"):state=="failed"?QStringLiteral("Mismatch"):
     state=="committed"||slice.workerReportedCommit?QStringLiteral("Sent"):slice.active&&atWork?QStringLiteral("Computing"):QStringLiteral("Assigned");
}
bool cardWorkSource(const QString& source,const QJsonObject& frame){
 if(isMiningCardIdentity(source.toStdString()))return true;
 if(!frame.value("pgn_remote_card").toBool())return false;
 const auto at=source.indexOf('@');
 if(at<0)return false;
 const auto identity=source.left(at);
 static const QRegularExpression computer("\\A[0-9a-f]{64}\\z");
 return identity.startsWith("OPENCL-PCI-")&&isMiningCardIdentity(identity.toStdString())&&computer.match(source.mid(at+1)).hasMatch();
}
QString resourceLabel(const QString& source,const QJsonObject& frame){
 if(source=="GPU")return source;
 if(cardWorkSource(source,frame))return frame.value("pgn_card_name").toString("GPU");
 return QString("CPU %1 #%2").arg(source.section('/',1,1),source.section('/',2,2));
}
QString ticketNumber(const QString& value){
 static const QRegularExpression decimal("^[1-9][0-9]{0,79}$");
 return decimal.match(value).hasMatch()?value:QString{};
}
QString ticketNumberFromFrame(const QJsonObject& frame){
 const auto number=ticketNumber(frame.value("ticket_number").toVariant().toString());
 if(!number.isEmpty())return number;
 // Earlier engine hosts carry the lease number in the exact search title.
 const auto title=frame.value("title").toString();
 return title.startsWith("Ticket ")?ticketNumber(title.mid(7)):QString{};
}
double ease(double x){x=std::clamp(x,0.,1.);return x*x*(3-2*x);}
QImage glow(const QColor& color){
 QImage image(40,40,QImage::Format_ARGB32_Premultiplied);image.fill(Qt::transparent);
 QPainter painter(&image);QRadialGradient gradient(QPointF(20,20),20);
 auto core=color;core.setAlpha(200);gradient.setColorAt(0,core);core.setAlpha(0);gradient.setColorAt(1,core);
 painter.fillRect(image.rect(),gradient);return image;
}
// Visual rank follows the existing merit classification; it never changes rewards.
double coinRadius(MeritTier tier){
 switch(tier){
 case MeritTier::Gold:return 4.5;
 case MeritTier::Silver:return 3.7;
 case MeritTier::Bronze:return 3.0;
 case MeritTier::NearMiss:return 2.4;
 default:return 1.6;
 }
}
void workMark(QPainter& painter,const QPointF& point,const QString& letter,const QColor& color,bool audited,double opacity=1.){
 painter.save();painter.setOpacity(opacity);painter.translate(point);
 if(audited){painter.setBrush(Qt::NoBrush);painter.setPen(QPen(QColor(149,255,202,185),1.2));painter.drawEllipse(QRectF(-12,-15,24,9));}
 painter.setBrush(QColor("#071b23"));painter.setPen(QPen(color,1.2));
 if(letter=="A")painter.drawEllipse(QPointF(),7,7);else painter.drawRoundedRect(QRectF(-7,-7,14,14),2,2);
  if(letter=="R"){painter.drawLine(QPointF(-4,-2),QPointF(4,-2));painter.drawLine(QPointF(-4,2),QPointF(3,2));painter.drawLine(QPointF(-4,5),QPointF(1,5));}
  else{QFont font("Consolas");font.setPixelSize(10);font.setBold(true);painter.setFont(font);painter.setPen(color);painter.drawText(QRectF(-7,-7,14,14),Qt::AlignCenter,letter);}painter.restore();
}
struct Port {QString id;QRectF card;QPointF point;};
QColor faded(QColor color,int alpha){color.setAlpha(std::clamp(alpha,0,255));return color;}
QColor blend(const QColor& a,const QColor& b,double amount){
 amount=std::clamp(amount,0.,1.);return QColor::fromRgbF(std::lerp(a.redF(),b.redF(),amount),std::lerp(a.greenF(),b.greenF(),amount),std::lerp(a.blueF(),b.blueF(),amount));
}
}
class GapFlowOverlay final : public QWidget {
public:
 explicit GapFlowOverlay(MiningTicketProgress* rail) : QWidget(rail->parentWidget()), rail_(rail) {
  setObjectName("pgn-card-gap-flow");setStyleSheet("background:transparent;border:0;");setAutoFillBackground(false);
  setAttribute(Qt::WA_TransparentForMouseEvents);setAttribute(Qt::WA_NoSystemBackground);setAttribute(Qt::WA_TranslucentBackground);
  for (const auto& color : {QColor("#bde9e4"),QColor("#62cfff"),QColor("#69cf8b"),QColor("#ff6474"),QColor("#cd7f32"),QColor("#c0c0c0"),QColor("#ffd700")})
   halo(color);
  show();raise();
 }
 // Where the gaps may be drawn: never over a card, nor over the words of the rail.
 QRegion sky() const {
  const QPoint offset=rail_->mapTo(parentWidget(),QPoint(0,0))-pos();
  QRegion safe(rect());
  for (const auto& port : ports_) safe-=QRegion(port.card.translated(-QPointF(pos())).adjusted(-2,-2,2,2).toAlignedRect());
  return safe-QRegion(QRect(0,offset.y()+StripHeight,width(),rail_->height()-StripHeight));
 }
 // What is asked again is what is drawn: the cards and the tables under the sheet are left alone.
 void repaintSky() {
  if (!rail_ || !parentWidget()) return;
  const auto now=sky();
  if (now==asked_) update(now); else update();
  asked_=now;
 }
 void synchronize() {
  if (!rail_ || !rail_->canvas_ || !parentWidget()) return;
  ports_.clear();int top=rail_->y();
  const QRectF viewport(rail_->canvas_->mapTo(parentWidget(),QPoint()),rail_->canvas_->size());
  for (const auto& value : rail_->canvas_->property("pgn_card_layout").toJsonArray()) {
   const auto card=value.toObject();const auto rect=card.value("rect").toArray();
   if (card.value("visible")!=true || rect.size()!=4) continue;
   QRectF area(rect[0].toDouble(),rect[1].toDouble(),rect[2].toDouble(),rect[3].toDouble());
   area.moveTopLeft(rail_->canvas_->mapTo(parentWidget(),area.topLeft().toPoint()));
   const auto visible=area.intersected(viewport);if (visible.width()<8) continue;
   ports_.append({card.value("id").toString(),area,QPointF(visible.center().x(),area.bottom()+2)});
   top=std::min(top,int(std::floor(area.bottom()))+1);
  }
  const QRect area(0,top,parentWidget()->width(),std::max(1,rail_->y()+rail_->height()-top));
  if (geometry()!=area) {setGeometry(area);raise();}
 }
protected:
 void paintEvent(QPaintEvent*) override {
  if (!rail_) return;
  QElapsedTimer cost;cost.start();QPainter painter(this);painter.setRenderHint(QPainter::Antialiasing);
  const QPointF offset=rail_->mapTo(parentWidget(),QPoint(0,0))-pos();
  const auto box=rail_->bar().translated(offset);const auto center=box.center();
  painter.setClipRegion(sky());
  const auto now=rail_->clock_.elapsed();const double seconds=now/1000.;
  const auto source=[&](const QString& id,double seed) {
   for (const auto& port : ports_) if (port.id.compare(id,Qt::CaseInsensitive)==0)
    return port.point-QPointF(pos())+QPointF((seed-.5)*std::min(180.,port.card.width()*.55),0);
   return QPointF(center.x(),std::min(box.top()-18.,offset.y()+3.));
  };
  const auto particle=[&](QPointF at,QColor color,double opacity,double radius) {
   const auto& light=halo(color);
   painter.save();painter.setOpacity(std::clamp(opacity,0.,1.));
   painter.drawImage(QRectF(at.x()-radius*4,at.y()-radius*4,radius*8,radius*8),light);
   painter.setPen(Qt::NoPen);painter.setBrush(color);painter.drawEllipse(at,radius,radius);painter.restore();
   return !light.isNull();
  };
  const QColor incoming=rail_->flow_.audit()?QColor("#62cfff"):QColor("#bde9e4");
  const auto incomingFlow=[&](const QString& producer,double activity,bool audit,double dim=1.){
   const auto color=audit?QColor("#62cfff"):QColor("#bde9e4");
   const int population=3+int(activity*13);
   for (int i=0;i<population;++i) {
    const double rhythm=flowSeed(i+37+qHash(producer)%997),travel=seconds*(.18+activity*.27+rhythm*.19)+rhythm*13;
    const auto cycle=std::uint32_t(std::floor(travel));const double u=travel-std::floor(travel);
    const double seed=flowSeed(std::uint32_t(i)*65537+cycle*7919+17);
    const auto from=source(producer,seed);
    const auto at=livingFlowPoint(from,center,u,seed,seconds,30.);
    const auto tail=livingFlowPoint(from,center,std::max(0.,u-.035),seed,seconds,30.);
    painter.setPen(QPen(faded(color,int(40*dim)),.7));painter.drawLine(tail,at);
    particle(at,color,(.16+.38*std::sin(u*3.14159265))*dim,.9+seed*.8);
    if(i==0&&audit)workMark(painter,at,"A",color,false,.65+.35*std::sin(u*3.14159265));
   }
  };
  if(rail_->flow_.moving()&&!rail_->resourceActivity_.rows().contains(rail_->flow_.producer()))incomingFlow(rail_->flow_.producer(),rail_->flow_.activity(),rail_->flow_.audit());
  // The sources not selected (Alex, 19 Dec 2026): their stream and their finds still fly from their card into the
  // cloud, dimmed; a real gap (above ordinary) stays bright. Nothing of theirs leaves the cloud.
  for(auto it=rail_->workViews_.cbegin();it!=rail_->workViews_.cend();++it){
   if(it.key()==rail_->workSource_)continue;
   const auto& flow=it->flow;
   if(flow.moving()&&!rail_->resourceActivity_.rows().contains(flow.producer()))incomingFlow(flow.producer(),flow.activity(),flow.audit(),.45);
   for(const auto& event:flow.events()){
    const double ageMs=now-event.born;const auto timing=gapFlightTiming(event.tier);
    if(ageMs<0||ageMs>=timing.inboundMs)continue;
    const bool notable=event.tier!=MeritTier::Ordinary;
    particle(livingFlowPoint(source(event.producer,event.seed),center,ageMs/timing.inboundMs,event.seed,seconds,28.),
             notable?meritColor(event.tier,incoming):incoming,notable?.9:.32,1.9+.4*std::sin(seconds*2.7+event.seed*17));
   }
  }
  QJsonArray resourceFlows;
  for(auto it=rail_->resourceActivity_.rows().cbegin();it!=rail_->resourceActivity_.rows().cend();++it){
   if(it->moving)incomingFlow(it.key(),it->activity,false);
   const auto origin=source(it.key(),.5);resourceFlows.append(QJsonObject{{"device",it.key()},{"active",it->moving},{"x",origin.x()},{"y",origin.y()}});
  }
  rail_->setProperty("pgn_ticket_resource_flows",resourceFlows);
  QVector<const GapFlowEvent*> labels;
  for (const auto& event : rail_->flow_.events()) if (event.tier!=MeritTier::Ordinary && now-event.born>3000) labels.append(&event);
  std::sort(labels.begin(),labels.end(),[this](const auto* a,const auto* b) {
   if (rail_->flow_.record(*a)!=rail_->flow_.record(*b)) return rail_->flow_.record(*a);
   if (a->tier!=b->tier) return int(a->tier)>int(b->tier);
   return a->born>b->born;
  });
  if (labels.size()>3) labels.resize(3);
  const double reach=std::max(32.,box.width()*.34);
  const QPointF receiver(center.x()+reach,center.y());
  const QPointF blackHole(center.x()-reach,center.y()),chainPort(box.right()-25,center.y());
  rail_->setProperty("pgn_ticket_audit_markers",rail_->flow_.moving()&&rail_->flow_.audit()?1:0);
  QJsonArray workTokens,reportHits;
  QHash<QString,QPointF> reportPositions;
  const QPointF queueFront = chainPort + QPointF(-12,0);
  // 19A: the reports settled in this session stay as small golden blocks at the end of the thread.
  const QPointF threadEnd(box.right()-3,center.y());
  const int settled=std::min(report_marks::Kept,int(std::count_if(rail_->landings_.cbegin(),rail_->landings_.cend(),[now](const auto& one){
   return one.audited&&one.visualAt>=0&&now>=one.visualAt+RosetteValidationMs;})));
  for(int i=0;i<settled;++i)report_marks::kept(painter,report_marks::keptAt(threadEnd,i),1.);
  struct {QPointF at;QString text;QColor color;qint64 since{-1};} said;
  const auto visible = [now](const auto& entry) {
   return (entry.complete || entry.confirmed) &&
          (entry.visualAt<0 || (entry.audited&&now < entry.visualAt + RosetteValidationMs));
  };
  const auto leaving = std::find_if(rail_->landings_.cbegin(),rail_->landings_.cend(),
   [&](const auto& entry) {
    return visible(entry) && entry.audited && entry.confirmed && !entry.block.isEmpty() &&
           entry.visualAt>=0;
   });
  using Landing = std::remove_reference_t<decltype(*leaving)>;
  QVector<const Landing*> queue;
  if(leaving!=rail_->landings_.cend())queue.append(&*leaving);
  for(auto at=rail_->landings_.cbegin();at!=rail_->landings_.cend()&&queue.size()<3;++at)
   if(at!=leaving&&visible(*at))queue.append(&*at);

  const double push = leaving==rail_->landings_.cend() ? 0. :
      ease((now-leaving->visualAt-RosetteMorphMs-RosetteHoldMs)/double(RosetteExitMs));
  for(int slot=0;slot<queue.size();++slot){
   const auto& entry=*queue[slot];
   const bool validating=leaving!=rail_->landings_.cend()&& &entry==&*leaving;
   const QPointF holding=queueFront-QPointF(slot*29,0);
   // The rosette becomes a block the moment its report is seen in a block.
   const double merge=entry.blockAt>=0?ease((now-entry.blockAt)/double(RosetteMorphMs)):0.;
   const double blue=validating?ease((push-.36)/.64):0.;
   // It leaves towards its place at the end of the thread.
   const QPointF place=report_marks::keptAt(threadEnd,std::min(settled,report_marks::Kept-1));
   const QPointF position=holding+(validating?(place-holding)*push:QPointF(push*29,0))+QPointF(0,RosetteRestOffset*(1.-merge));
   const qint64 since=std::max({entry.complete?entry.born:qint64(-1),entry.blockAt,entry.audited?entry.visualAt:qint64(-1)});
   const double grown=since>=0&&now>=since?report_marks::grown(now-since):1.;
   const auto visualKey=reportVisualKey(entry.request,entry.ticket);
   const double scale=reportVisualScale(visualKey);
   const double opacity=validating?1.-ease((push-.76)/.24):1.;
   // Green as soon as the audits pass, even while an earlier block still leaves.
   const QColor state=validating?blend(QColor("#95ffca"),QColor("#ffd700"),blue):
                      entry.audited?QColor("#95ffca"):entry.confirmed?QColor("#69c9e4"):QColor("#b4cec8");
   painter.save();
   painter.setOpacity(opacity);
   if(blue>0.){
    QRadialGradient glow(position,22);
    glow.setColorAt(0,faded(QColor("#ffd700"),int(120*blue)));
    glow.setColorAt(.48,faded(QColor("#ffd700"),int(50*blue)));
    glow.setColorAt(1,QColor(255,215,0,0));
    painter.setPen(Qt::NoPen);
    painter.setBrush(glow);
    painter.drawEllipse(position,22,22);
   }
   drawReportVisual(painter,position,visualKey,state,seconds,scale*grown*(validating?1.-.4*push:1.),merge);
   // The two arcs wait open, then close together: Horizon reads one answer for the two audits.
   const double closed=entry.audited&&entry.visualAt>=0?motion::soft((now-entry.visualAt)/double(report_marks::Close)):0.;
   if(entry.confirmed&&(!validating||push<.36))report_marks::arcs(painter,position,8.4*scale*grown+3,closed,state,QColor("#95ffca"));
   painter.restore();
   if(validating&&settled<report_marks::Kept)report_marks::kept(painter,place,1.-opacity);
   if(since>said.since&&since>=entry.toldFrom&&!entry.old&&now-since<report_marks::Says){
    const auto number=reportVisuals().value(visualKey).number;
    said={position,(number.isEmpty()?QString("Ticket"):"Ticket "+number)+(since==entry.visualAt?" · Both audits passed":since==entry.blockAt?" · In a block":" · Report ready"),
          since==entry.visualAt?QColor("#95ffca"):since==entry.blockAt?QColor("#69c9e4"):QColor("#b4cec8"),since};
   }
   if(opacity>.25){
    const auto hit=position-offset;
    reportHits.append(QJsonObject{{"request",entry.request},{"ticket",entry.ticket},{"confirmed",entry.confirmed},
                                  {"audited",entry.audited},{"x",hit.x()},{"y",hit.y()}});
   }
   reportPositions.insert(entry.ticket,holding+QPointF(0,RosetteRestOffset));
   workTokens.append(QJsonObject{{"ticket_id",entry.ticket},{"request_id",entry.request},
                                 {"kind","range"},{"report_included",entry.confirmed},
                                 {"audited",entry.audited},{"x",position.x()},{"y",position.y()},
                                 {"morph",merge},{"exit_blue",blue},{"opacity",opacity},{"scale",scale}});
  }
  if(said.since>=0)report_marks::says(painter,{said.at.x(),center.y()-30},{box.left(),box.top()-20,box.width(),box.height()},said.text,said.color,now-said.since);
  rail_->setProperty("pgn_ticket_work_tokens",workTokens);
  rail_->setProperty("pgn_ticket_report_hits",reportHits);
  const bool alive=rail_->flow_.moving()||rail_->resourceActivity_.moving()||!rail_->flow_.events().isEmpty()||!rail_->flow_.collected().isEmpty()||!rail_->flow_.departing().isEmpty();
  // Ambient motion (collector rings, sink, lens ripple) stops where it is and
  // resumes from there; it never snaps back to its first frame.
  const double beat=rail_->flowBeat_.advance(now,alive);rail_->setProperty("pgn_ticket_flow_beat",beat);
  // The right-hand collector is a destination, not a declaration that an audit
  // or a monetary reward has passed. The underlying Best table retains results.
  painter.setBrush(Qt::NoBrush);
  for (int i=0;i<3;++i) {
   const double angle=beat*(i%2?-.21:.16)+i*1.7;
   painter.save();painter.translate(receiver);painter.rotate(angle*180/3.14159265);
   painter.setPen(QPen(QColor(77,175,170,42),.8));painter.drawEllipse(QPointF(),29+i*7,7+i*2);painter.restore();
  }
  const auto collectionPointAt=[&](const GapFlowEvent& gap,double time) {
   const double angle=gap.seed*6.2831853+time*(.055+gap.seed*.06);
   const double radius=10+flowSeed(std::uint32_t(gap.seed*65535)+13)*std::min(100.,box.width()*.12);
   return receiver+QPointF(std::cos(angle)*radius,std::sin(angle)*(6+gap.seed*10));
  };
  const auto collectionPoint=[&](const GapFlowEvent& gap){return collectionPointAt(gap,seconds);};
  rail_->hits_.clear();
  for(const auto& node:rail_->flow_.collected()){
   if(now<node.arrives)continue;
   const auto& gap=node.gap;auto at=collectionPoint(gap);
   const bool hover=rail_->hovered_==gap.pair;
   if(hover){const auto mouse=rail_->pointer_+offset;const auto delta=mouse-at;const double length=std::hypot(delta.x(),delta.y());if(length>.1)at+=delta*(std::min(4.,length*.15)/length);}
   const QColor color=meritColor(gap.tier,QColor("#69cf8b"));
   const bool notable=gap.tier!=MeritTier::Ordinary;
   particle(at,color,notable?.9:.45,coinRadius(gap.tier));
   rail_->hits_.append({gap.pair,at-offset});
   if(rail_->flow_.record(gap)){painter.setPen(color);painter.drawText(QRectF(at.x()-5,at.y()-16,12,12),Qt::AlignCenter,"★");}
   if(hover||rail_->pulsed_==gap.pair&&now-rail_->pulsedAt_<850){
    const double pulse=hover?.35:std::clamp((now-rail_->pulsedAt_)/850.,0.,1.);
    painter.setBrush(Qt::NoBrush);painter.setPen(QPen(faded(QColor("#effffb"),int(220*(1-pulse))),1));painter.drawEllipse(at,6+pulse*10,6+pulse*10);
    QFont font("Consolas");font.setPixelSize(11);painter.setFont(font);painter.setPen(color);painter.drawText(QRectF(at.x()-38,at.y()-25,76,14),Qt::AlignCenter,QString::number(gap.gap));
   }
  }
  QJsonArray hitRows;for(const auto& hit:rail_->hits_)hitRows.append(QJsonObject{{"pair",hit.pair},{"x",hit.point.x()},{"y",hit.point.y()}});rail_->setProperty("pgn_ticket_collection_hits",hitRows);
  for(const auto& node:rail_->flow_.departing()){
   const double t=std::clamp((now-node.leaves)/double(node.toSink?1700:node.ticketTransition?RosetteCollectMs:1700),0.,1.);
   const auto destination=reportPositions.constFind(node.gap.ticket());
   if(node.ticketTransition&&!node.toSink&&(destination==reportPositions.cend()||t>=1.))continue;
   const QPointF holding=destination==reportPositions.cend()?queueFront:destination.value();
   const QPointF exit=node.toSink?blackHole+QPointF(std::cos(node.gap.seed*6.28)*24,std::sin(node.gap.seed*6.28)*10):node.ticketTransition?holding:QPointF(receiver.x()+100,center.y()-20);
   const double leaveSeconds=node.leaves/1000.;QPointF origin=collectionPointAt(node.gap,leaveSeconds);
   if(node.flight){const auto& event=*node.flight;const double age=node.flightAge*1000.;
    const auto timing=gapFlightTiming(event.tier);
    if(age<timing.inboundMs)origin=livingFlowPoint(source(event.producer,event.seed),center,age/timing.inboundMs,event.seed,leaveSeconds,28.);
    else if(age<timing.reactionEndMs()){const double phase=(age-timing.inboundMs)/timing.reactionMs,angle=phase*(6+event.seed*5)+event.seed*13;origin=center+QPointF(std::cos(angle)*(10-7*phase),std::sin(angle)*(6-4*phase));}
    else{const bool notable=event.tier!=MeritTier::Ordinary||node.flightFromBest;const QPointF destination=node.flightFromBest?collectionPointAt(node.gap,leaveSeconds):notable?receiver:blackHole+QPointF(std::cos(event.seed*6.28)*24,std::sin(event.seed*6.28)*10);origin=livingFlowPoint(center,destination,(age-timing.reactionEndMs())/timing.outboundMs,event.seed,leaveSeconds,17.);}
   }
   auto at=livingFlowPoint(origin,exit,t,node.gap.seed,seconds,12.);double opacity=node.ticketTransition?1.:std::min(1.,(1-t)*2);
   if(node.toSink&&t>=1.){const double swallowed=std::clamp((now-node.leaves-1700)/500.,0.,1.);const double angle=node.gap.seed*6.28+swallowed*9;at=blackHole+QPointF(std::cos(angle)*24,std::sin(angle)*10)*std::sqrt(1-swallowed);}
   particle(at,meritColor(node.gap.tier,QColor("#69cf8b")),opacity,coinRadius(node.gap.tier)*(1-t*.1)*(node.ticketTransition&&!node.toSink?opacity:1.));
  }
  double reaction=0;QColor resonance=alive?(rail_->flow_.audit()?QColor("#62cfff"):QColor("#69cf8b")):QColor("#426b70");
  const GapFlowEvent* measured=nullptr;
  for (const auto& event : rail_->flow_.events()) {
   const double age=(now-event.born)/1000.;if (age<0) continue;
   const auto* retained=rail_->flow_.collected(event);const auto color=meritColor(event.tier,retained?QColor("#69cf8b"):incoming);const bool notable=event.tier!=MeritTier::Ordinary||retained;
   const double radius=1.9+.4*std::sin(seconds*2.7+event.seed*17);
   const auto timing=gapFlightTiming(event.tier);
   const auto ageMs=age*1000.;
   const auto initialColor=event.tier==MeritTier::Ordinary?incoming:color;
   if (ageMs<timing.inboundMs) {
    particle(livingFlowPoint(source(event.producer,event.seed),center,ageMs/timing.inboundMs,event.seed,seconds,28.),initialColor,.9,radius);
   } else if (ageMs<timing.reactionEndMs()) {
    const double t=(ageMs-timing.inboundMs)/timing.reactionMs,pulse=std::sin(t*3.14159265);
    if (pulse>reaction) {reaction=pulse;resonance=blend(initialColor,color,ease(t));measured=&event;}
    const double angle=t*(6+event.seed*5)+event.seed*13;
    // The colour is a blend while the gap is measured; it keeps its halo.
    ++reactionParticles_;
    if(particle(center+QPointF(std::cos(angle)*(10-7*t),std::sin(angle)*(6-4*t)),blend(initialColor,color,ease(t)),1.,std::lerp(2.5,coinRadius(event.tier),ease(t))))++reactionHalos_;
   } else {
    const double transit=(ageMs-timing.reactionEndMs())/timing.outboundMs;
    const int slot=labels.indexOf(&event);
    const QPointF destination=retained?collectionPoint(retained->gap):notable?receiver:blackHole+QPointF(std::cos(event.seed*6.28)*24,std::sin(event.seed*6.28)*10);
    QPointF at=livingFlowPoint(center,destination,transit,event.seed,seconds,17.);
    double fade=1.;
    if (transit>=1. && retained) continue;
    if (transit>=1.) {
     const double settling=(ageMs-timing.arrivalMs())/1000.;
     if (notable) {
      const double lane=slot>=0?slot:std::fmod(event.seed*19,3.);
      const double angle=event.seed*6.28+settling*(.7+event.seed*.8);
      const double orbit=(13+lane*17)*std::clamp((event.lifetime()/1000.-age)/1.7,0.,1.);
      at=receiver+QPointF(std::cos(angle)*orbit,std::sin(angle)*(4+lane*3));
      fade=std::clamp((event.lifetime()/1000.-age)/.8,0.,1.);
     } else {
      const double absorption=std::clamp(settling/.5,0.,1.);const double angle=event.seed*6.28+absorption*9.;
      at=blackHole+QPointF(std::cos(angle)*24,std::sin(angle)*10)*std::sqrt(1-absorption);fade=1.;
     }
    }
    if (transit<.65) {
     const double impulse=std::clamp(transit/.65,0.,1.);painter.setBrush(Qt::NoBrush);
     painter.setPen(QPen(faded(color,int((1-impulse)*65)),.8));painter.drawEllipse(center,38+impulse*42,8+impulse*8);
    }
    particle(at,color,fade,coinRadius(event.tier));
    if (notable && transit>=.7 && slot>=0) {
     painter.setOpacity(fade);painter.setPen(color);QFont font("Consolas");font.setPixelSize(10);painter.setFont(font);
     // Stable label lanes remain legible while the entities themselves orbit.
     const double labelX=receiver.x()+(slot-1)*76;
     painter.drawText(QRectF(labelX-36,box.bottom()-6,72,13),Qt::AlignCenter,(rail_->flow_.record(event)?QString("★ "):QString{})+QString::number(event.gap));
     painter.setOpacity(1.);
    }
   }
  }
  // The ordinary stream winds into a quiet visual sink. No data operation is
  // attached to this black hole: reports and counts remain source-owned.
  painter.save();painter.translate(blackHole);painter.rotate(-14);painter.setBrush(Qt::NoBrush);
  QConicalGradient accretion(QPointF(),beat*12);accretion.setColorAt(0,QColor(78,163,183,25));accretion.setColorAt(.35,QColor(153,219,223,190));accretion.setColorAt(.65,QColor(59,116,153,80));accretion.setColorAt(1,QColor(78,163,183,25));
  painter.setPen(QPen(QBrush(accretion),1.7));painter.drawEllipse(QPointF(),27,9);painter.setPen(QPen(QColor(99,168,181,80),.8));painter.drawEllipse(QPointF(),13,13);
  painter.setBrush(QColor("#000407"));painter.setPen(QPen(QColor(98,182,199,145),1.));painter.drawEllipse(QPointF(),8,8);painter.restore();
  // Prime anchors deform a lens as the candidate is measured. Interference is
  // decorative; exact progress, merit, record status and audits stay separate.
  const double half=52+reaction*11;
  QPainterPath membrane;membrane.moveTo(center-QPointF(half,0));
  for (int side : {-1,1}) for (int i=0;i<=40;++i) {
   const double u=side<0?double(i)/40:1.-double(i)/40;
   const double envelope=std::sin(u*3.141592653589793);
   const double ripple=(std::sin(u*15+beat*1.8)+flowNoise(.27+u,beat*.6))*(.8+reaction*2)*envelope;
   membrane.lineTo(center+QPointF(-half+2*half*u,side*(17+reaction*3)*std::pow(envelope,.65)+ripple));
  }
  membrane.closeSubpath();painter.setPen(QPen(faded(resonance,30),6));painter.setBrush(Qt::NoBrush);painter.drawPath(membrane);
  QLinearGradient skin(center-QPointF(half,0),center+QPointF(half,0));
  skin.setColorAt(0,faded(resonance,25));skin.setColorAt(.5,QColor(3,22,29,245));skin.setColorAt(1,faded(resonance,25));
  painter.setBrush(skin);painter.setPen(QPen(faded(resonance,170),1));painter.drawPath(membrane);
  painter.save();painter.setClipPath(membrane,Qt::IntersectClip);painter.setBrush(Qt::NoBrush);
  for (int i=0;i<3;++i) {const double radius=9+std::fmod(beat*8+i*15,46.);painter.setPen(QPen(faded(resonance,int(48*(1-radius/60))),.7));painter.drawEllipse(center,radius,radius*.5);}
  painter.restore();
  const double separation=24+reaction*9;painter.setPen(QPen(faded(resonance,135),1));painter.drawLine(center-QPointF(separation,0),center+QPointF(separation,0));
  for (int side : {-1,1}) {
   const auto anchor=center+QPointF(side*separation,0);painter.setBrush(QColor("#071c24"));painter.setPen(QPen(resonance,1.2));painter.drawEllipse(anchor,4,4);
   painter.setPen(QPen(faded(resonance,60),.7));painter.setBrush(Qt::NoBrush);painter.drawEllipse(anchor,7+reaction*2,7+reaction*2);
  }
  QFont font("Consolas");font.setPixelSize(10);painter.setFont(font);painter.setPen(resonance);
  painter.drawText(QRectF(center.x()-separation-8,center.y()-20,16,12),Qt::AlignCenter,"p");
  painter.drawText(QRectF(center.x()+separation-8,center.y()-20,16,12),Qt::AlignCenter,"q");
  painter.drawText(QRectF(center.x()-35,center.y()+4,70,12),Qt::AlignCenter,measured?QString("Δ %1").arg(measured->gap):rail_->flow_.audit()?QString("AUDIT"):QString("Δ / ln p"));
  rail_->setProperty("pgn_ticket_flow_reaction_particles",reactionParticles_);rail_->setProperty("pgn_ticket_flow_reaction_halos",reactionHalos_);
  const auto elapsed=cost.nsecsElapsed();rail_->setProperty("pgn_ticket_animation_paint_ns",elapsed);
  rail_->setProperty("pgn_ticket_animation_paint_max_ns",std::max(rail_->property("pgn_ticket_animation_paint_max_ns").toLongLong(),elapsed));
 }
private:
 // Halos are made on demand, one image per close shade. A particle changing
 // colour inside the lens is a blend that no fixed list of colours can hold:
 // looked up by exact colour, it was drawn with an empty image.
 const QImage& halo(const QColor& color){
  const QRgb shade=color.rgb()|0x00070707;
  auto found=glows_.constFind(shade);
  if(found==glows_.cend()){
   if(glows_.size()>=192)glows_.clear();
   found=glows_.insert(shade,glow(QColor::fromRgb(shade)));
  }
  return *found;
 }
 QPointer<MiningTicketProgress> rail_;QVector<Port> ports_;QRegion asked_;QHash<QRgb,QImage> glows_;
 qulonglong reactionParticles_{},reactionHalos_{};
};
MiningTicketProgress::MiningTicketProgress(QWidget* parent):QWidget(parent){
 setObjectName("pgn-ticket-progress-rail");setFixedHeight(PrimaryWorkHeight);setMouseTracking(true);clock_.start();timer_.setInterval(33);
 connect(&timer_,&QTimer::timeout,this,[this]{if(!isVisible())return;const bool wasMoving=flow_.moving();
  const bool startupWasShown=property("pgn_mining_startup").toJsonObject().value("visible").toBool();
  const auto startup=observeStartup();
  // The launching GPU card breathes with the rail: a light repaint of the canvas, ten times a second, only during the startup.
  if(startup.visible&&canvas_&&clock_.elapsed()-canvasPulseAt_>=100){canvasPulseAt_=clock_.elapsed();canvas_->update();}
 flow_.expire(clock_.elapsed());pollAuditVerdicts();pollLandings();if(results_)flow_.setVisibleBest(results_->property("pgn_visible_best").toJsonObject(),clock_.elapsed());setProperty("pgn_ticket_collection_size",flow_.collected().size());setProperty("pgn_ticket_collection_departing",flow_.departing().size());
  const bool resourceChanged=resourceActivity_.expire(clock_.elapsed());
  bool backgroundMoving=false;
  for(auto it=workViews_.begin();it!=workViews_.end();++it)if(it.key()!=workSource_){
   it->flow.expire(clock_.elapsed());backgroundMoving|=it->flow.moving()||!it->flow.events().isEmpty();
  }
  if(steps_.moving(clock_.elapsed())||backgroundMoving||resourceChanged||resourceActivity_.moving()||wasMoving!=flow_.moving()||flow_.moving()||workMarksActive(clock_.elapsed())||!flow_.events().isEmpty()||!flow_.collected().isEmpty()||!flow_.departing().isEmpty()||frame_.value("phase")=="Starting"||frame_.value("phase")=="Stopping"||startup.visible||startupWasShown!=startup.visible){
   // The words and the track change with a measurement, which asks for all of it; between two of them only the field breathes.
   const bool fieldOnly=height()==PrimaryWorkHeight&&!startup.visible&&!startupWasShown&&!steps_.moving(clock_.elapsed())&&!resourceChanged&&wasMoving==flow_.moving();
   if(!fieldOnly)update();
   else if(const bool shaken=pressure(clock_.elapsed())>0||fieldPressure_>0;(shaken||flow_.moving())&&clock_.elapsed()-fieldAt_>=(shaken?ShakenFieldMs:QuietFieldMs)){
    stripStale_=true;update(0,0,width(),StripHeight);
   }
   ensureOverlay();if(overlay_){overlay_->synchronize();overlay_->repaintSky();}
  }});timer_.start();
}
MiningTicketProgress::~MiningTicketProgress(){delete gold_.data();delete overlay_.data();}
StartupView MiningTicketProgress::observeStartup(){
 const bool desired=canvas_&&!frame_.value("pgn_remote_card").toBool()&&canvas_->property("pgn_network_desired_on").toBool();
 const auto gateway=window()?window()->property("pgn_gold_gateway_state").toString():QString{};
 const auto process=canvas_?canvas_->property("pgn_worker_process_state").toJsonObject():QJsonObject{};
 const auto view=startup_.observe(startupFacts(frame_,desired,gateway,process),clock_.elapsed());
 QJsonArray steps;
 for(const auto& step:view.steps)steps.append(QJsonObject{{"key",step.key},{"label",step.label},
  {"state",step.state==StartupStepState::Done?"done":step.state==StartupStepState::Active?"active":"pending"}});
 setProperty("pgn_mining_startup",QJsonObject{{"visible",view.visible},{"active",view.active>=0?view.steps[view.active].key:QString{}},
  {"steps",steps},{"step_elapsed_s",view.visible?int(startup_.stepElapsedMs(clock_.elapsed())/1000):0}});
 if(canvas_){
  const QString step=view.visible?view.steps[view.active].label:QString{};
  // {steps done, steps}, for the outline of the card: {0, 0} when nothing starts.
  const int done=int(std::count_if(view.steps.cbegin(),view.steps.cend(),[](const auto& one){return one.state==StartupStepState::Done;}));
  const QPoint sides=view.visible||(done&&done==view.steps.size())?QPoint(done,int(view.steps.size())):QPoint();
  if(canvas_->property("pgn_mining_startup_step").toString()!=step||canvas_->property("pgn_mining_startup_sides").toPoint()!=sides){
   canvas_->setProperty("pgn_mining_startup_step",step);canvas_->setProperty("pgn_mining_startup_sides",sides);canvas_->update();}
 }
 return view;
}
// 16A: the find of a Gold, whichever card made it.
void MiningTicketProgress::showGold(const GapFlowModel& flow){
 if(flow.audit())return;
 for(const auto& event:flow.events()){
  if(event.tier!=MeritTier::Gold||goldSeen_.contains(event.identity))continue;
  goldSeen_.append(event.identity);if(goldSeen_.size()>64)goldSeen_.removeFirst();
  if(!gold_){
   auto* over=parentWidget();
   while(over&&results_&&!over->isAncestorOf(results_)&&!over->isWindow())over=over->parentWidget();
   if(!over)return;
   gold_=new GoldFound(over,this,[this,over]{return QPointF(mapTo(over,QPoint()))+bar().center();});
  }
  gold_->found(event.pair,event.gap,event.merit,results_?results_->findChild<QTableWidget*>("pgn-results-best"):nullptr);
 }
}
QRectF MiningTicketProgress::bar()const{return {16,28,double(std::max(1,width()-32)),50};}
void MiningTicketProgress::ensureOverlay(){if(!overlay_&&canvas_&&parentWidget())overlay_=new GapFlowOverlay(this);}
void MiningTicketProgress::bindSourceCanvas(QWidget* canvas){canvas_=canvas;if(canvas_)canvas_->setProperty("pgn_card_geometry_enabled",true);ensureOverlay();}
void MiningTicketProgress::bindResultsView(QWidget* view){results_=view;}
void MiningTicketProgress::setRecordEligibility(const QJsonArray& pairs){flow_.setEligibility(pairs);if(overlay_)overlay_->update();}
void MiningTicketProgress::presentResourceActivity(const QString& device,const QJsonObject& status,bool connected){
 const auto previous=resourceActivity_.rows().value(device);
 resourceActivity_.observe(device,status,connected,clock_.elapsed());
 const auto current=resourceActivity_.rows().value(device);
 const bool changed=current.connected!=previous.connected||current.enabled!=previous.enabled;
 if(workViews_.contains(device)&&changed)update();
 // The sheet lies over the cards, the rail and the tables: painted for nothing, it has them all painted again.
 ensureOverlay();if(overlay_){overlay_->synchronize();if(changed||current.moving||previous.moving)overlay_->repaintSky();}
}
bool MiningTicketProgress::selectWorkSource(const QString& source){
 if(source!=workSource_&&source!="GPU"&&!workViews_.contains(source))return false;
 if(source!=workSource_){auto& old=workViews_[workSource_];old.flow=flow_;old.cycle=cycleHistory_;workSource_=source;++legacyAuditGeneration_;legacyAuditWatch_={};legacyAuditScope_={};legacyAuditSnapshot_={};auditVerdicts_={};steps_.forget();const auto view=workViews_.value(source);flow_=view.flow;cycleHistory_=view.cycle;frame_={};}
 auto value=workViews_.value(source).frame;
 if(value.isEmpty())value={{"schema","PGN_HORIZON_MINING_VIEW_V1"},{"phase","Waiting for a ticket"},{"source_device",source},{"source_stale",true},{"scopes",QJsonObject{}}};
 updateWorkHeight();applyFrame(value);if(onWorkSelected)onWorkSelected(value);
 setProperty("pgn_selected_work_source",source);return true;
}
void MiningTicketProgress::forgetWorkSource(const QString& source){
 if(source=="GPU"||!workViews_.contains(source))return;
 if(source==workSource_)selectWorkSource("GPU");
 workViews_.remove(source);updateWorkHeight();update();
}
void MiningTicketProgress::present(const QJsonObject& frame){
 if(!coherentMiningCycleFrame(frame))return;
 const auto device=frame.value("source_device").toString();
 // Voie B (lot 144): another card of this computer, mining with its own worker, is a source of its own (its UUID);
 // the attached card stays "GPU".
 const bool card=frame.value("pgn_card_worker").toBool()&&cardWorkSource(device,frame);
 const auto source=device.startsWith("CPU/")||card?device:QString("GPU");
 if(source!="GPU"&&!card&&!QRegularExpression("^CPU/[A-Za-z0-9_.-]{1,100}/[0-9]+$").match(source).hasMatch())return;
 // Eight for this computer and eight for the others: the cards shown from elsewhere never push out one of its own.
 const auto elsewhere=[](const QJsonObject& work){return work.value("pgn_remote_card").toBool();};
 if(source!="GPU"&&!workViews_.contains(source)&&std::count_if(workViews_.keyValueBegin(),workViews_.keyValueEnd(),[&](const auto& view){
     return view.first!="GPU"&&elsewhere(view.second.frame)==elsewhere(frame);})>=8)return;
 workViews_[source].frame=frame;
 updateWorkHeight();
 if(source!=workSource_){
  // Alex, 19 Dec 2026: every card switched ON keeps sending its finds into the cloud (dimmed, real gaps bright);
  // what leaves the cloud and every table concern only the selected source.
  auto& view=workViews_[source];view.cycle.observe(frame);view.flow.observe(frame,device,clock_.elapsed());showGold(view.flow);
  update();ensureOverlay();if(overlay_){overlay_->synchronize();overlay_->update();}
  if(onWorkBeside)onWorkBeside(frame);
  return;
 }
 applyFrame(frame);if(onWorkSelected)onWorkSelected(frame);
 setProperty("pgn_selected_work_source",source);
}
void MiningTicketProgress::applyFrame(const QJsonObject& frame){
 if(auditVerdictScope(frame_)!=auditVerdictScope(frame)){
  ++legacyAuditGeneration_;
  legacyAuditSnapshot_={};auditVerdicts_={};
  nextAuditLookupAt_=0;
 }
 const auto remember=[this](const QJsonObject& packet){
  if(packet.value("work_role")=="audit")return;
  const auto ticket=packet.value("ticket_id").toString(),request=packet.value("request_id").toString();
  if(ticket.isEmpty()||!QRegularExpression("^[0-9a-f]{64}$").match(request).hasMatch())return;
  QVector<MeritTier> signature;
  for(const auto& node:flow_.collected())
   if(node.gap.ticket()==ticket)signature.append(node.gap.tier);
  const auto number=ticketNumberFromFrame(packet);
  rememberReportVisual(reportVisualKey(request,ticket),std::move(signature),number);
  for(auto& entry:landings_)if(entry.ticket==ticket&&entry.request==request){if(!entry.complete&&packet.value("phase")=="Report ready"){entry.complete=true;entry.born=clock_.elapsed();}return;}
  Landing entry;entry.ticket=ticket;entry.request=request;entry.complete=packet.value("phase")=="Report ready";entry.born=clock_.elapsed();entry.old=frame_.isEmpty();landings_.append(entry);
  while(landings_.size()>32)landings_.removeFirst();
 };
 if(frame_.value("ticket_id")!=frame.value("ticket_id"))remember(frame_);
 if(frame.value("phase")=="Report ready")remember(frame);
 cycleHistory_.observe(frame);
 const auto producer=frame.value("source_device").toString();
 frame_=frame;flow_.observe(frame,!producer.isEmpty()?producer:canvas_?canvas_->property("pgn_managed_source_device").toString():QString{},clock_.elapsed());showGold(flow_);
 // A phase is evidence of a failure, not evidence that a retry or durable save
 // succeeded. Keep the complete current reason reachable when the row elides.
 const bool attention=frame.value("phase")=="Needs attention";
 const auto reason=frame.value("message").toString().trimmed().left(4096);
 const auto auditCompletion=auditCompletionStatus(frame);
 QStringList auditDetails;
 if(!auditCompletion.isEmpty())auditDetails.append(auditCompletion);
 const auto cycle=frame.value("audit_service").toObject().value("cycle").toObject();
 const auto regular=cycle.value("audits").toArray();
 if(!frame.value("source_stale").toBool()&&cycle.value("schema")=="PGN_MINING_CYCLE_VIEW_V1"&&regular.size()==2)
  for(int slot=0;slot<2;++slot)if(regular[slot].toObject().value("state")=="unavailable")
   auditDetails.append(QString("Audit %1/2 skipped because no eligible independent work was available.").arg(slot+1));
 setToolTip(attention?QString("<qt><b>%1</b><br>%2</qt>").arg(miningProblem(reason).toHtmlEscaped(),
     (reason.isEmpty()?QString("Open Diagnostics for the failure details"):reason).toHtmlEscaped().replace("\n","<br>")):
     auditDetails.isEmpty()?QString{}:QString("<qt>%1</qt>").arg(auditDetails.join('\n').toHtmlEscaped().replace("\n","<br>")));
 setAccessibleDescription(attention?miningAttentionStatus(reason):
     frame.value("phase")=="Synchronizing"?chainSyncCaption:auditDetails.join(' '));
 setProperty("pgn_ticket_flow_received",QVariant::fromValue(flow_.received()));setProperty("pgn_ticket_flow_coalesced",QVariant::fromValue(flow_.coalesced()));
 ensureOverlay();update();if(overlay_){overlay_->synchronize();overlay_->update();}
}
void MiningTicketProgress::setOwnCard(bool own){
 if(own==ownCard_)return;
 ownCard_=own;updateWorkHeight();update();
}
QVector<MiningTicketProgress::CardWork> MiningTicketProgress::cardWorks()const{
 QVector<CardWork> out;
 for(auto it=workViews_.constBegin();it!=workViews_.constEnd();++it){
  if(it.key().startsWith("CPU/"))continue;
  const bool chosen=it.key()==workSource_;
  CardWork work;work.frame=chosen?frame_:it->frame;
  if(work.frame.isEmpty())continue;
  const auto& history=chosen?cycleHistory_:it->cycle;
  const auto cycle=miningCycleProgress(chosen?cycleFrame():work.frame,history.audits(),history.search());
  const auto phase=work.frame.value("phase").toString();
  const bool late=work.frame.value("source_stale").toBool(),searching=phase=="Searching",atWork=!late&&(searching||phase=="Auditing"||phase=="Waiting for storage");
  const double total=work.frame.value("positions_total").toString().toDouble(),done=work.frame.value("positions").toString().toDouble();
  if(cycle.known){
   if(!cycle.preparing)work.progress=cycle.fraction;
   if(searching||phase=="Auditing")work.eta=cycle.cycleEta;
   const auto verdicts=chosen&&!late?auditVerdicts_:QJsonArray{};
   for(const auto& slice:cycle.slices)
    if(slice.role!="search")work.audits.append(auditWord(slice,confirmedProgressAuditState(verdicts,slice.auditRef),atWork));
  }else if(total>0)work.progress=std::clamp(done/total,0.,1.);
  out.append(work);
 }
 return out;
}
QJsonObject MiningTicketProgress::cycleFrame()const{
 return legacyAuditScope_==legacyAuditScope(frame_)&&!legacyAuditScope_.isEmpty()&&!legacyAuditSnapshot_.isEmpty()
     ?withLegacyAuditRefs(frame_,legacyAuditSnapshot_):frame_;
}
QStringList MiningTicketProgress::worksBeside()const{
 auto out=workViews_.keys();out.removeOne(workSource_);if(!ownCard_)out.removeOne("GPU");return out;
}
void MiningTicketProgress::updateWorkHeight(){
 const auto rows=worksBeside().size();
 const int wanted=PrimaryWorkHeight+ConcurrentWorkRowHeight*rows;
 if(height()!=wanted)setFixedHeight(wanted);
}

void MiningTicketProgress::paintConcurrentWork(QPainter& painter){
 QFont font("Segoe UI");font.setPixelSize(12);painter.setFont(font);
 const auto metrics=painter.fontMetrics();
 QJsonArray rows;
 int top=PrimaryWorkHeight;
 const int available=std::max(1,width()-32);
 const auto beside=worksBeside();
 for(auto it=workViews_.constBegin();it!=workViews_.constEnd();++it){
  const auto& source=it.key();
  if(!beside.contains(source))continue;
  const auto& frame=it->frame;
  const bool audit=frame.value("work_role")=="audit";
  const auto resource=resourceActivity_.rows().constFind(source);
  const bool disconnected=resource!=resourceActivity_.rows().constEnd()&&!resource->connected;
  auto phase=frame.value("phase").toString("Waiting for a ticket");
  if(disconnected)phase="Disconnected";
  else if(phase=="Searching"){
   if(resource!=resourceActivity_.rows().constEnd()&&resource->enabled==false)phase="Paused";
   else if(frame.value("source_stale").toBool())phase="Last reported";
   else if(audit)phase="Auditing";
  }
  const auto title=frame.value("title").toString(audit?"Network audit":"Network ticket");
  bool doneOk=false,totalOk=false;
  const auto done=frame.value("positions").toString().toDouble(&doneOk);
  const auto total=frame.value("positions_total").toString().toDouble(&totalOk);
  const bool measured=doneOk&&totalOk&&std::isfinite(done)&&std::isfinite(total)&&total>0&&done>=0&&done<=total;
  const double fraction=measured?done/total:0.;
  const auto auditCompletion=disconnected?QString{}:auditCompletionStatus(frame);
  const QString status=phase=="Synchronizing"?chainSyncCaption:
      !auditCompletion.isEmpty()?auditCompletion:
      phase=="Needs attention"?miningProblem(frame.value("message").toString()):
      measured?phase+QString(" · %1%").arg(100*fraction,0,'f',2):phase;
  const auto color=disconnected?QColor("#a7b8bf"):QColor("#8cb9ec");
  painter.fillRect(QRect(16,top,available,ConcurrentWorkRowHeight-2),QColor("#0b222b"));
  const int textWidth=std::max(1,available-16);
  const int statusWidth=std::min(textWidth/2,metrics.horizontalAdvance(status)+2);
  const int labelWidth=std::max(1,textWidth-statusWidth-9);
  painter.setPen(QColor("#def2f3"));
  painter.drawText(QRect(24,top,labelWidth,19),Qt::AlignVCenter,metrics.elidedText(resourceLabel(source,frame)+" · "+title,Qt::ElideRight,labelWidth));
  painter.setPen(color);
  painter.drawText(QRect(24+textWidth-statusWidth,top,statusWidth,19),Qt::AlignRight|Qt::AlignVCenter,metrics.elidedText(status,Qt::ElideRight,statusWidth));
  if(measured){
   painter.fillRect(QRectF(24,top+19,textWidth,2),QColor("#284655"));
   painter.fillRect(QRectF(24,top+19,textWidth*fraction,2),color);
  }
  rows.append(QJsonObject{{"source",source},{"title",title},{"phase",phase},
                         {"fraction",measured?QJsonValue(fraction):QJsonValue()}});
  top+=ConcurrentWorkRowHeight;
 }
 setProperty("pgn_ticket_concurrent_work",rows);
}

double MiningTicketProgress::pressure(qint64 now)const{
 double strongest=0.;
 for(const auto& event:flow_.events()){
  const auto age=now-event.born;const auto timing=gapFlightTiming(event.tier);
  if(age>=timing.inboundMs&&age<=timing.reactionEndMs())
   strongest=std::max(strongest,std::sin(double(age-timing.inboundMs)/timing.reactionMs*3.14159265));
 }
 return strongest;
}
void MiningTicketProgress::paintEvent(QPaintEvent* event){
 // Every change asks for the whole rail. What asks for the strip alone is the field, or what flies over it.
 const bool stripOnly=event->region().boundingRect().bottom()<StripHeight&&!visibleRegion().subtracted(event->region()).isEmpty();
 QPainter painter(this);
 if(!stripOnly){stripStale_=true;draw(painter);return;}
 const qreal pixels=devicePixelRatioF();const QSize size(qCeil(width()*pixels),qCeil(StripHeight*pixels));
 if(strip_.size()!=size||strip_.devicePixelRatio()!=pixels){strip_=QPixmap(size);strip_.setDevicePixelRatio(pixels);stripStale_=true;}
 if(std::exchange(stripStale_,false)){strip_.fill(Qt::transparent);QPainter kept(&strip_);draw(kept);}
 painter.drawPixmap(0,0,strip_);
}
void MiningTicketProgress::draw(QPainter& painter){
 painter.setRenderHint(QPainter::Antialiasing);
 const auto phase=frame_.value("phase").toString("Waiting for a ticket");const bool active=phase=="Searching",transition=phase=="Starting"||phase=="Stopping",storageWait=phase=="Waiting for storage";
 const auto role=frame_.value("work_role").toString();
 const bool audit=role=="audit"||(role.isEmpty()&&frame_.value("audit_service").toObject().value("active_role")=="audit");
 QString displayPhase=phase;
 if(audit){
  if(active)displayPhase="Auditing";
  else if(phase=="Starting")displayPhase="Preparing audit";
  else if(phase=="Report ready")displayPhase="Audit computed";
  else if(phase=="Paused")displayPhase="Audit paused";
 }
 const auto startup=observeStartup();
 const auto accent=transition||startup.visible?QColor("#ffbd69"):QColor("#69efc5");
 // Breath of the active startup step: presentation only, it measures nothing.
 const double startupPulse=.5+.5*std::sin(clock_.elapsed()/1000.*2*3.14159265/1.4);
 const double total=frame_.value("positions_total").toString().toDouble(),done=frame_.value("positions").toString().toDouble();
 const auto cycle=miningCycleProgress(cycleFrame(),cycleHistory_.audits(),cycleHistory_.search());
 const auto fraction=total>0?std::optional<double>(std::clamp(done/total,0.,1.)):std::nullopt;
 const auto trackFraction=cycle.known?cycle.markerFraction:fraction;
 if(cycle.known&&(active||phase=="Auditing"))displayPhase=cycle.phase;
 if(startup.visible)displayPhase=startup.caption()+QString(" · %1 s").arg(startup_.stepElapsedMs(clock_.elapsed())/1000);
 const auto field=bar();
 // The spindle breathes only while work moves, and holds its shape when it stops.
 const double seconds=railBeat_.advance(clock_.elapsed(),flow_.moving()||startup.visible);setProperty("pgn_ticket_rail_beat",seconds);
 const double pressure=this->pressure(clock_.elapsed());
 // The field is kept as a picture, whatever asks for the rail meanwhile. Where it
 // stops, it is drawn as it stands.
 const qreal pixels=devicePixelRatioF();const QSize fieldSize(qCeil(width()*pixels),qCeil((field.bottom()+24)*pixels));
 if(fieldPicture_.size()!=fieldSize||fieldPicture_.devicePixelRatio()!=pixels||fieldAccent_!=accent||
    ((fieldPressure_!=pressure||fieldBeat_!=seconds)&&(clock_.elapsed()-fieldAt_>=(pressure>0||fieldPressure_>0?ShakenFieldMs:QuietFieldMs)||(pressure<=0&&!flow_.moving()&&!startup.visible)))){
 fieldAt_=clock_.elapsed();fieldAccent_=accent;fieldPressure_=pressure;fieldBeat_=seconds;
 if(fieldPicture_.size()!=fieldSize)fieldPicture_=QImage(fieldSize,QImage::Format_ARGB32_Premultiplied);
 fieldPicture_.setDevicePixelRatio(pixels);fieldPicture_.fill(Qt::transparent);
 const auto contour=[&](int side,double u){
  const double x=std::lerp(field.left(),field.right(),u);
  const double center=std::exp(-std::pow((u-.5)/.09,2.));
  const double collector=std::exp(-std::pow((u-.85)/.12,2.));
  const double envelope=std::pow(std::sin(u*3.14159265),.55);
  const double breath=(std::sin(u*16+seconds*.9)+std::sin(u*29-seconds*.7))*(1.+pressure*1.5);
  return QPointF(x,field.center().y()+side*(5+center*(11+pressure*3)+collector*8)*envelope+breath*envelope);
 };
 GapField drawn;
 for(int i=0;i<=GapField::Segments;++i){const double u=double(i)/GapField::Segments;drawn.top[i]=contour(-1,u);drawn.bottom[i]=contour(1,u);}
 drawn.mist={{{0,QColor(5,25,29,25)},{.48,QColor(7,53,58,140)},{.85,QColor(9,47,51,115)},{1,QColor(5,25,29,25)}}};
 drawn.wide=faded(accent,12);drawn.thin=faded(accent,90);
 drawn.draw(fieldPicture_);
 }
 painter.drawImage(0,0,fieldPicture_);
 // The ticket's exact fraction has its own quiet track. The deforming field
 // above is event presentation and can never advance this measurement.
 constexpr double trackY=84.,trackHeight=9.;
 const QPointF trackEnd(field.right(),trackY);
 const QRectF trackBox(field.left(),trackY-trackHeight/2,field.width(),trackHeight);
 const auto block=[&painter](const QRectF& area,const QBrush& brush,const QPen& pen=Qt::NoPen){
  painter.setPen(pen);painter.setBrush(brush);painter.drawRoundedRect(area,2,2);
 };
 block(trackBox,QColor("#0d262c"));
 // 17A: the cursor glides between two measurements; every figure is already the last one.
 const auto now=clock_.elapsed();
 const auto scope=frame_.value("audit_service").toObject().value("cycle").toObject().value("request_id").toString();
 steps_.begin(workSource_+(scope.isEmpty()?frame_.value("ticket_id").toString():scope),motion::Motion::possible(this));
 std::optional<double> measuredAt,cursorAt;int stepNumber=0;
 if(trackFraction&&!cycle.preparing&&!startup.visible){
  measuredAt=std::lerp(field.left(),field.right(),*trackFraction);
  cursorAt=std::lerp(field.left(),field.right(),steps_.cursor(*trackFraction,now));
 }
 QFont sliceFont("Consolas");sliceFont.setPixelSize(10);const QFontMetrics sliceMetrics(sliceFont);
 QJsonArray trackSlices;
 if(startup.visible){
  // Task CH: the track shows the real startup steps. A finished step is filled and ticked, the running
  // one is crossed by a moving light (motion, never a measured fraction), the next ones stay dashed.
  const QColor doneColor("#69efc5"),liveColor("#ffbd69"),idleColor("#658a96");
  const int count=startup.steps.size();
  QJsonArray startupSlices;
  for(int i=0;i<count;++i){
   const auto& step=startup.steps[i];
   const double left=std::lerp(field.left(),field.right(),double(i)/count),right=std::lerp(field.left(),field.right(),double(i+1)/count);
   const QRectF area(left,trackBox.top(),std::max(0.,right-left-2),trackHeight);
   QColor color=idleColor;
   if(step.state==StartupStepState::Done){color=doneColor;block(area,faded(doneColor,250));}
   else if(step.state==StartupStepState::Active){
    color=liveColor;block(area,faded(liveColor,45),QPen(faded(liveColor,int(90+120*startupPulse)),.8));
    const double sweep=std::fmod(clock_.elapsed()/1600.,1.),tail=std::max(12.,area.width()*.28);
    const double head=area.left()+(area.width()+tail)*sweep;
    QLinearGradient glow(head-tail,0,head,0);glow.setColorAt(0,faded(liveColor,0));glow.setColorAt(1,faded(liveColor,230));
    painter.save();painter.setClipRect(area);block(QRectF(head-tail,area.top(),tail,trackHeight),glow);painter.restore();
   }else block(area,faded(idleColor,20),QPen(faded(idleColor,100),.8,Qt::DashLine));
   const QString name=(step.state==StartupStepState::Done?QStringLiteral("\u2713 "):QString{})+step.label;
   painter.setFont(sliceFont);
   painter.setPen(step.state==StartupStepState::Active?faded(liveColor,int(150+105*startupPulse)):color);
   painter.drawText(QRectF(left,trackBox.bottom()+1,area.width(),11),Qt::AlignCenter,sliceMetrics.elidedText(name,Qt::ElideRight,int(area.width())));
   startupSlices.append(QJsonObject{{"key",step.key},{"color",color.name()},{"x",left},{"width",area.width()}});
  }
  trackSlices=startupSlices;
  setProperty("pgn_ticket_cycle_fraction",QVariant{});setProperty("pgn_ticket_audit_colors",QVariant{});
 }else if(cycle.known){
  double offset=0;QJsonArray auditColors;int auditNumber=0;
  const auto verdicts=frame_.value("source_stale").toBool()?QJsonArray{}:auditVerdicts_;
  const auto workPhase=frame_.value("phase");
  const bool showAssignedSlice=(workPhase=="Searching"||workPhase=="Auditing"||storageWait)&&!frame_.value("source_stale").toBool();
  for(const auto& slice:cycle.slices){
   const auto state=confirmedProgressAuditState(verdicts,slice.auditRef);
   QColor color("#658a96");
   if(slice.role=="search")color=QColor("#69efc5");
   else if(!state.isEmpty()&&state!="assigned")color=auditStatusPresentation(state).color;
   else if(slice.workerReportedCommit)color=auditStatusPresentation("committed").color;
   else if(slice.active&&showAssignedSlice)color=auditStatusPresentation("assigned").color;  // violet while it runs, blue once done
   else if(state=="assigned")color=auditStatusPresentation(state).color;
   if(slice.role!="search")auditColors.append(color.name());
   const auto named=color;
   const auto look=steps_.look(stepNumber++,slice.auditRef.value("audit_id").toString(),color,slice.role!="search"&&state=="passed",now);
   color=look.color;
   const double left=std::lerp(field.left(),field.right(),offset),right=std::lerp(field.left(),field.right(),offset+slice.weight);
   const QRectF background(left,trackBox.top(),std::max(0.,right-left-2),trackHeight);
   // The filled part ends under the cursor while it glides.
   const double reached=measuredAt&&*measuredAt>=left&&*measuredAt<=right?std::clamp(*cursorAt-left,0.,background.width()):background.width();
   if(slice.pendingAssignment)block(background,faded(color,20),QPen(faded(color,100),.8,Qt::DashLine));
   else if(slice.skipped)block(background,QBrush(faded(color,160),Qt::BDiagPattern),QPen(faded(color,180),.8));
   else{
    block(background,faded(color,45));
    if(slice.fraction>0)block(QRectF(left,trackBox.top(),std::min(reached,background.width()*slice.fraction),trackHeight),faded(color,250));
   }
   // A passed audit keeps its tick.
   if(background.width()>=14)motion::drawCheck(painter,background.center(),.8,look.tick,QColor("#04261f"),1.8);
   if(look.ring>0){
    painter.setBrush(Qt::NoBrush);painter.setPen(QPen(faded(color,int(255*look.ring)),1.6));
    const double out=6*(1-look.ring);painter.drawRoundedRect(background.adjusted(-1.5-out,-1.5-out,1.5+out,1.5+out),4+out,4+out);
    material::gleam(painter,background,3,QColor("#ffffff"),1-look.ring,.75);
   }
   // Each slice carries its name in its own colour; a narrow slice keeps a
   // short form instead of a clipped word.
   const QString name=slice.role=="search"?QStringLiteral("SEARCH"):
       slice.role=="catch_up"?QStringLiteral("EXTRA AUDIT"):QString("AUDIT %1").arg(++auditNumber);
   const QString brief=slice.role=="search"?QStringLiteral("S"):
       slice.role=="catch_up"?QStringLiteral("A+"):QString("A%1").arg(auditNumber);
   const QString label=sliceMetrics.horizontalAdvance(name)+4<=background.width()?name:
       sliceMetrics.horizontalAdvance(brief)+2<=background.width()?brief:QString{};
   if(!label.isEmpty()){
    painter.setFont(sliceFont);painter.setPen(color);
    painter.drawText(QRectF(left,trackBox.bottom()+1,background.width(),11),Qt::AlignCenter,label);
   }
   trackSlices.append(QJsonObject{{"name",name},{"label",label},{"color",named.name()},{"x",left},{"width",background.width()}});
   offset+=slice.weight;
  }
  setProperty("pgn_ticket_audit_colors",auditColors);
  setProperty("pgn_ticket_cycle_fraction",cycle.preparing?QVariant{}:QVariant(cycle.fraction));
  setProperty("pgn_ticket_cycle_eta_seconds",(active||phase=="Auditing")&&cycle.cycleEta?QVariant(*cycle.cycleEta):QVariant{});
 }else{
  setProperty("pgn_ticket_cycle_fraction",QVariant{});setProperty("pgn_ticket_audit_colors",QVariant{});
 }
 QJsonValue cursorX;
 if(cursorAt){
  const QPointF measured(*cursorAt,trackY);
  if(!cycle.known){
   block(trackBox,faded(accent,45));
   block(QRectF(trackBox.left(),trackBox.top(),measured.x()-trackBox.left(),trackHeight),faded(accent,250));
  }
  // A bright bar with a soft halo marks the measured position.
  QRadialGradient halo(measured,9);halo.setColorAt(0,faded(accent,120));halo.setColorAt(1,faded(accent,0));
  painter.setPen(Qt::NoPen);painter.setBrush(halo);painter.drawEllipse(measured,9,9);
  painter.setBrush(QColor("#eafff5"));painter.drawRoundedRect(QRectF(measured.x()-1.5,trackY-8.5,3,17),1.5,1.5);
  cursorX=*measuredAt;
 }
 setProperty("pgn_ticket_track",QJsonObject{{"y",trackY},{"height",trackHeight},{"slices",trackSlices},{"cursor_x",cursorX}});
 QFont titleFont("Segoe UI");titleFont.setPixelSize(13);titleFont.setWeight(QFont::DemiBold);painter.setFont(titleFont);
 QString title=frame_.contains("bits")?(cycle.known?cycle.title:frame_.value("title").toString(audit?"Network audit":"Network ticket"))+QString(" · %1 bits").arg(frame_.value("bits").toInt()):audit?QString("Network audit"):QString("Network work · awaiting assignment");
 const bool elsewhere=frame_.value("pgn_remote_card").toBool();  // nothing this computer says of itself is said of it
 if(elsewhere||height()>PrimaryWorkHeight)title=resourceLabel(workSource_,frame_)+" · "+title;
 const double rate=frame_.value("eta_rate").toDouble();const auto eta=active&&rate>0&&std::isfinite(rate)&&total>0?std::optional<double>(std::max(0.,total-done)/rate):std::nullopt;
 const auto line=miningStatusLine(frame_,canvas_&&!elsewhere?canvas_->property("pgn_local_runtime_stage").toString():QString{},
                                  canvas_&&!elsewhere?canvas_->property("pgn_local_runtime_status").toString():QString{});
 if(!frame_.contains("bits")&&!audit&&miningNoLocalGpu(line))
  title.replace(QStringLiteral("Network work · awaiting assignment"),miningNoGpuTitle(canvas_->property("pgn_silent_computers").toStringList()));
 const bool attention=line.problem;
 const auto auditCompletion=auditCompletionStatus(frame_);
 const QString status=!line.text.isEmpty()?line.text:
      phase=="Synchronizing"?chainSyncCaption:
      !auditCompletion.isEmpty()?auditCompletion:displayPhase+(fraction?QString(" · ≈ %1%").arg(100* *fraction,0,'f',2):QString{});
 QString positions;
 if(frame_.contains("positions_total")){
  const auto total=frame_.value("positions_total").toString();
  positions=audit?QString("Complete audit · ")+positionFormats(total).inlineText()
                 :compactPositionFormats(total).inlineText();
  positions+=" positions";
 }
 QString remaining;
 if(eta&&std::isfinite(*eta)&&*eta<365.*86400){const auto value=qint64(std::ceil(*eta));remaining=QString("ETA ≈ %1:%2:%3").arg(value/3600,2,10,QChar('0')).arg(value/60%60,2,10,QChar('0')).arg(value%60,2,10,QChar('0'));}
 const auto clockText=[](qint64 seconds){
  return QString("%1:%2:%3").arg(seconds/3600,2,10,QChar('0'))
      .arg(seconds/60%60,2,10,QChar('0')).arg(seconds%60,2,10,QChar('0'));
 };
 if(cycle.known&&!cycle.preparing&&(active||phase=="Auditing")){
  const auto estimate=[&clockText](std::optional<double> seconds){
   if(!seconds||!std::isfinite(*seconds)||*seconds<0||*seconds>=365.*86400)return QString("—");
   return QString("≈ ")+clockText(qint64(std::ceil(*seconds)));
  };
  remaining="Cycle ETA "+estimate(cycle.cycleEta);
  if(audit)remaining+=" · audit "+estimate(cycle.taskEta);
 }
 QString elapsedText;
 if(active&&!audit&&!cycle.preparing){
  const auto sample=frame_.value("ticket_search_elapsed_ns").toString();
  bool measured=false;
  const auto elapsedNs=sample.toLongLong(&measured);
  const bool fresh=!frame_.value("source_stale").toBool()&&!frame_.value("sample_stale").toBool();
  const bool hasElapsed=fresh&&measured&&elapsedNs>0&&elapsedNs<365LL*86400*1000000000
      &&QString::number(elapsedNs)==sample;
  elapsedText="Elapsed "+(hasElapsed?clockText(elapsedNs/1000000000):QString("—"));
 }
 QStringList durations;
 if(!attention){
  if(!remaining.isEmpty())durations.append(remaining);
  if(!elapsedText.isEmpty())durations.append(elapsedText);
 }
 remaining=durations.join(" · ");
 // One row under the track. In an ordinary state the percentage is the single
 // hero figure, the state sits in a pill and the durations stay in the
 // background. A narrow window folds the durations first, then the pill; the
 // title elides last. A named problem keeps its full sentence instead.
 constexpr double rowY=100.,rowHeight=20.;
 constexpr int gap=12;
 const int contentLeft=16,contentRight=width()-18,available=std::max(1,contentRight-contentLeft);
 const bool ordinary=line.text.isEmpty()&&phase!="Synchronizing"&&auditCompletion.isEmpty();
 const QColor stateColor=line.stopped?QColor("#ff8f8f"):line.problem?QColor("#ffbd69"):accent;
 const QFontMetrics titleMetrics(titleFont);
 const int titleNatural=titleMetrics.horizontalAdvance(title)+2;
 const auto box=[](const QRectF& area){return QJsonArray{area.x(),area.y(),area.width(),area.height()};};
 QJsonObject heroLayout;
 int rightEdge=contentRight;
 if(ordinary){
  QFont heroFont("Consolas");heroFont.setPixelSize(19);heroFont.setWeight(QFont::DemiBold);
  QFont pillFont("Segoe UI");pillFont.setPixelSize(11);
  QFont durationFont("Consolas");durationFont.setPixelSize(10);
  const QFontMetrics heroMetrics(heroFont),pillMetrics(pillFont),durationMetrics(durationFont);
  // A saved ticket's percentage is not this startup's progress: it comes back with the first GPU speed.
  const QString percent=fraction&&!startup.visible?QString("%1%").arg(100* *fraction,0,'f',2):QString{};
  const int percentWidth=percent.isEmpty()?0:heroMetrics.horizontalAdvance(percent)+2;
  const int pillWidth=pillMetrics.horizontalAdvance(displayPhase)+18;
  int durationWidth=0;
  for(const auto& text:durations)durationWidth=std::max(durationWidth,durationMetrics.horizontalAdvance(text)+2);
  const int titleFloor=std::min(titleNatural,140);
  const auto needed=[&](bool withDurations,bool withPill){
   return titleFloor+(percentWidth?gap+percentWidth:0)+(withPill?gap+pillWidth:0)+(withDurations?gap+durationWidth:0);
  };
  const bool showDurations=durationWidth>0&&needed(true,true)<=available;
  const bool showPill=percent.isEmpty()||needed(showDurations,true)<=available;
  if(showDurations){
   const double lineHeight=rowHeight/durations.size();
   painter.setFont(durationFont);
   for(int i=0;i<durations.size();++i){
    painter.setPen(QColor(i==0?"#9cbdbb":"#6f9794"));
    painter.drawText(QRectF(rightEdge-durationWidth,rowY+i*lineHeight,durationWidth,lineHeight),Qt::AlignRight|Qt::AlignVCenter,durations[i]);
   }
   heroLayout.insert("durations",durations.join('\n'));
   heroLayout.insert("durations_rect",box(QRectF(rightEdge-durationWidth,rowY,durationWidth,rowHeight)));
   rightEdge-=durationWidth+gap;
  }
  if(percentWidth){
   const QRectF area(rightEdge-percentWidth,rowY,percentWidth,rowHeight);
   painter.setFont(heroFont);painter.setPen(QColor("#eafff5"));painter.drawText(area,Qt::AlignRight|Qt::AlignVCenter,percent);
   heroLayout.insert("percent",percent);heroLayout.insert("percent_px",heroFont.pixelSize());heroLayout.insert("percent_rect",box(area));
   rightEdge-=percentWidth+gap;
  }
  if(showPill){
   const QRectF pill(rightEdge-pillWidth,rowY+1,pillWidth,18);
   painter.setPen(QPen(startup.visible?faded(stateColor,int(110+145*startupPulse)):stateColor,startup.visible?1.2:.8));
   painter.setBrush(faded(stateColor,startup.visible?int(24+30*startupPulse):36));painter.drawRoundedRect(pill,9,9);
   painter.setFont(pillFont);painter.setPen(stateColor);painter.drawText(pill,Qt::AlignCenter,displayPhase);
   heroLayout.insert("pill",displayPhase);heroLayout.insert("pill_rect",box(pill));
   rightEdge-=pillWidth+gap;
  }
 }else{
  QFont metricFont("Consolas");metricFont.setPixelSize(12);
  const QFontMetrics metricMetrics(metricFont);
  const QString activity=status+(remaining.isEmpty()?QString{}:QString("  ·  ")+remaining);
  const int activityWidth=std::min(available*3/5,metricMetrics.horizontalAdvance(activity)+2);
  painter.setFont(metricFont);painter.setPen(stateColor);
  painter.drawText(QRectF(rightEdge-activityWidth,rowY,activityWidth,rowHeight),Qt::AlignRight|Qt::AlignVCenter,metricMetrics.elidedText(activity,Qt::ElideRight,activityWidth));
  rightEdge-=activityWidth+gap;
 }
 const int titleWidth=std::clamp(rightEdge-contentLeft,1,titleNatural);
 const QRectF titleArea(contentLeft,rowY,titleWidth,rowHeight);
 painter.setFont(titleFont);painter.setPen(QColor("#e1f6f0"));
 painter.drawText(titleArea,Qt::AlignLeft|Qt::AlignVCenter,titleMetrics.elidedText(title,Qt::ElideRight,titleWidth));
 heroLayout.insert("title_rect",box(titleArea));
 QFont detailFont("Segoe UI");detailFont.setPixelSize(12);painter.setFont(detailFont);painter.setPen(QColor("#9cbdbb"));
 const int detailLeft=contentLeft+titleWidth+gap,detailWidth=std::max(0,rightEdge-detailLeft);
 if(detailWidth>0)painter.drawText(QRectF(detailLeft,rowY,detailWidth,rowHeight),Qt::AlignLeft|Qt::AlignVCenter,painter.fontMetrics().elidedText(positions,Qt::ElideRight,detailWidth));
 setProperty("pgn_ticket_hero",heroLayout);
 setProperty("pgn_ticket_display_phase",attention?status:displayPhase);setProperty("pgn_ticket_progress_scope",cycle.preparing?"pre_ticket_audit":cycle.known?"ticket_cycle":"task");setProperty("pgn_ticket_header_rows",1);setProperty("pgn_ticket_header_height",height());
 paintConcurrentWork(painter);
 setProperty("pgn_ticket_eta_seconds",eta?QVariant(*eta):QVariant{});setProperty("pgn_ticket_progress_fraction",fraction?QVariant(*fraction):QVariant{});if(storageWait)setProperty("pgn_ticket_cycle_eta_seconds",QVariant{});
 setProperty("pgn_ticket_work_presentation",QJsonObject{{"role",audit?"audit":role},{"phase",displayPhase},{"title",title},{"status",status},{"problem",line.problem},{"quantity",positions},{"remaining",remaining}});
 setProperty("pgn_ticket_animation_active",flow_.moving());setProperty("pgn_ticket_animation_phase",flow_.moving()?QVariant(std::fmod(clock_.elapsed()/1000.,1.)):QVariant{});
 if(overlay_)overlay_->synchronize();
}
void MiningTicketProgress::bindAuditLookup(AuditLookup lookup) {
 auditLookup_=std::move(lookup);
 ++auditBinding_;
 auditLookupBusy_=false;
 auditRequests_={};auditVerdicts_={};legacyAuditScope_={};legacyAuditSnapshot_={};legacyAuditWatch_={};
 nextAuditLookupAt_=nextAuditRequestScanAt_=0;
 update();
}

void MiningTicketProgress::bindLegacyAuditLookup(LegacyAuditLookup lookup){
 legacyAuditLookup_=std::move(lookup);
 bindAuditLookup(auditLookup_);
}

void MiningTicketProgress::pollAuditVerdicts() {
 const auto now=clock_.elapsed();
 if((!auditLookup_&&!legacyAuditLookup_)||now<nextAuditRequestScanAt_)return;
 nextAuditRequestScanAt_=now+250;
 const auto cycle=miningCycleProgress(frame_,cycleHistory_.audits(),cycleHistory_.search());
 QJsonArray requests;
 for(const auto& slice:cycle.slices){
  if(!validProgressAuditRef(slice.auditRef))continue;
  const auto request=slice.auditRef.value("request");
  if(!requests.contains(request))requests.append(request);
 }
 const auto fallback=requests.isEmpty()&&legacyAuditLookup_?legacyAuditScope(frame_):QJsonObject{};
 if(requests!=auditRequests_||legacyAuditScope_!=fallback){
  if(legacyAuditScope_!=fallback){
   nextAuditLookupAt_=now;
   QJsonArray retained;
   if(fallback.value("request_id")==legacyAuditScope_.value("request_id")&&
      fallback.value("ticket_id")==legacyAuditScope_.value("ticket_id")){
    const auto wanted=fallback.value("extra_audit_ids").toArray();
    for(const auto& ref:legacyAuditWatch_)if(wanted.contains(ref.toObject().value("audit_id")))retained.append(ref);
   }
   legacyAuditWatch_=retained;
  }
  auditRequests_=requests;legacyAuditScope_=fallback;
  auditVerdicts_={};legacyAuditSnapshot_={};update();
 }
 if((requests.isEmpty()&&fallback.isEmpty())||auditLookupBusy_||now<nextAuditLookupAt_)return;
 auditLookupBusy_=true;
 const auto binding=auditBinding_;
 QPointer<MiningTicketProgress> weak(this);
 const auto generation=legacyAuditGeneration_;
 const auto done=[weak,binding,requests,fallback,generation](QJsonObject value,QString error){
  if(!weak||weak->auditBinding_!=binding)return;
  weak->auditLookupBusy_=false;
  const auto observed=weak->clock_.elapsed();
  if(requests!=weak->auditRequests_||fallback!=weak->legacyAuditScope_||
     generation!=weak->legacyAuditGeneration_)return;
  if(!error.isEmpty()){
   // Keep the last matching verdict during an explicit transport timeout.
   // Branch, epoch and identity conflicts invalidate it immediately.
   if(value.value("audit_read_timeout")!=true){
    weak->auditVerdicts_={};weak->legacyAuditSnapshot_={};weak->update();
   }
   weak->nextAuditLookupAt_=observed+1500;
   return;
  }
  weak->nextAuditLookupAt_=observed+(fallback.isEmpty()?5500:9500);
  // Replace the whole snapshot. Rows from different active-branch anchors
  // must never be combined into one set of completed audit indicators.
  weak->auditVerdicts_=value.value("audits").toArray();weak->steps_.answered();
  weak->legacyAuditSnapshot_=fallback.isEmpty()?QJsonObject{}:value;
  if(!weak->legacyAuditSnapshot_.isEmpty()){
   const auto ids=fallback.value("extra_audit_ids").toArray();
   QMap<QString,QJsonObject> locators;
   auto refs=weak->legacyAuditWatch_;
   for(const auto& ref:value.value("extra_refs").toArray())refs.append(ref);
   for(const auto& ref:refs){
    const auto entry=ref.toObject();
    const auto id=entry.value("audit_id").toString();
    if(!id.isEmpty()&&ids.contains(id))locators.insert(id,{{"audit_id",id},{"request",entry.value("request")},
        {"slot",entry.value("slot")},{"attempt",entry.value("attempt")}});
   }
   weak->legacyAuditWatch_={};
   for(const auto& locator:locators)weak->legacyAuditWatch_.append(locator);
  }
  weak->update();
 };
 if(fallback.isEmpty()&&auditLookup_)auditLookup_(requests,done);
 else if(!fallback.isEmpty()){
  auto watch=fallback;
  if(!legacyAuditWatch_.isEmpty())watch.insert("remembered",legacyAuditWatch_);
  legacyAuditLookup_(watch,done);
 }
 else auditLookupBusy_=false;
}

void MiningTicketProgress::bindTicketLookup(TicketLookup lookup){
 lookup_=std::move(lookup);++lookupGeneration_;++activeLookup_;lookupBusy_=false;nextLookupAt_=0;
 for(auto& entry:landings_){entry.checking=false;entry.nextCheck=0;entry.confirmed=entry.audited=false;entry.approvedAt=entry.visualAt=entry.blockAt=-1;entry.animatedBlock.clear();flow_.revokeReport(entry.ticket);}
 setProperty("pgn_ticket_landing_confirmed",false);setProperty("pgn_ticket_landing_audited",false);
}
bool MiningTicketProgress::workMarksActive(qint64 now)const{
 for(const auto& entry:landings_)if((entry.complete&&now-entry.born<RosetteCollectMs)||(entry.blockAt>=0&&now<entry.blockAt+report_marks::Says)||(entry.audited&&entry.visualAt>=0&&now<entry.visualAt+RosetteValidationMs))return true;
 return false;
}
void MiningTicketProgress::pollLandings(){
 if(!lookup_||lookupBusy_)return;
 const auto now=clock_.elapsed();
 if(now<nextLookupAt_)return;
 auto next=std::min_element(landings_.begin(),landings_.end(),[](const auto& a,const auto& b){return a.nextCheck<b.nextCheck;});
 if(next==landings_.end()||next->nextCheck>now)return;
 {
  auto& entry=*next;
  entry.checking=true;entry.nextCheck=now+(entry.audited?30000:LandingPollMs);nextLookupAt_=now+1000;
  lookupBusy_=true;
  // A queued animation uses a new active-branch proof at departure.
  const bool verifyDeparture=entry.audited&&entry.visualAt<0&&entry.approvedAt>=0&&now>=entry.approvedAt;
  const auto ticket=entry.ticket,request=entry.request;const auto generation=lookupGeneration_,query=++entry.query,lookupId=++activeLookup_;QPointer<MiningTicketProgress> weak(this);
  lookup_(request,[weak,ticket,request,generation,query,lookupId,verifyDeparture](QJsonObject state,QString error){
   if(!weak||weak->lookupGeneration_!=generation||!weak->lookupBusy_||weak->activeLookup_!=lookupId)return;
   weak->lookupBusy_=false;
   auto at=std::find_if(weak->landings_.begin(),weak->landings_.end(),[&](const auto& item){return item.ticket==ticket&&item.request==request&&item.checking&&item.query==query;});
   if(at==weak->landings_.end())return;
   const auto leases=state.value("leases").toArray();
   if(error.isEmpty()&&leases.size()==1){
    const auto lease=leases.first().toObject();
    if(lease.value("request")==request)
     rememberReportVisual(reportVisualKey(request,ticket),{},ticketNumber(lease.value("ticket_number").toString()));
   }
   const auto evidence=ticketFlowEvidence(request,ticket,state,error);
   const auto observedAt=weak->clock_.elapsed();
   // What was already settled when Horizon read this report for the first time is no event.
   if(at->old&&error.isEmpty()){at->old=false;at->toldFrom=observedAt+1;}
   at->checking=false;at->confirmed=evidence.included;at->block=evidence.block;
   if(evidence.included&&!at->complete){at->complete=true;at->born=observedAt;}
   if(!evidence.included)at->blockAt=-1;
   else if(at->blockAt<0)at->blockAt=observedAt;
   if(evidence.audited&&!at->animatedBlock.isEmpty()&&at->animatedBlock!=evidence.block){
    at->visualAt=-1;
    at->animatedBlock.clear();
    at->audited=false;
   }
   if(evidence.audited&&!at->audited&&at->visualAt<0){
    // No staged delay: the block turns green and leaves when the audits
    // pass. Only one block leaves at a time, so a later one waits its turn
    // and proves its branch again at departure.
    at->approvedAt=observedAt;
    for(const auto& other:weak->landings_)
     if(&other!=&*at&&other.audited)
      at->approvedAt=std::max(at->approvedAt,(other.visualAt>=0?other.visualAt:other.approvedAt)+RosetteValidationMs);
    if(at->approvedAt==observedAt){at->visualAt=observedAt;at->animatedBlock=evidence.block;}
    else at->nextCheck=at->approvedAt;
   }
   if(!evidence.audited){
    at->approvedAt=-1;
    if(at->visualAt>=0)at->visualAt=std::min(at->visualAt,observedAt-RosetteValidationMs);
    at->nextCheck=std::min(at->nextCheck,observedAt+LandingPollMs);
   }else if(verifyDeparture){
    qint64 waitUntil=observedAt;
    for(const auto& other:weak->landings_)
     if(&other!=&*at&&other.audited&&other.visualAt>=0)
      waitUntil=std::max(waitUntil,other.visualAt+RosetteValidationMs);
    if(waitUntil==observedAt){at->visualAt=observedAt;at->animatedBlock=evidence.block;}
    else at->nextCheck=waitUntil;
   }
   at->audited=evidence.audited;
   if(evidence.included)weak->flow_.confirmReport(ticket,weak->clock_.elapsed());else weak->flow_.revokeReport(ticket);
   QJsonArray deliveries;for(const auto& item:weak->landings_)deliveries.append(QJsonObject{{"ticket_id",item.ticket},{"request_id",item.request},{"confirmed",item.confirmed},{"audited",item.audited},{"block",item.block},{"block_shape",item.blockAt>=0},{"visual_started",item.visualAt>=0}});weak->setProperty("pgn_ticket_deliveries",deliveries);
   weak->setProperty("pgn_ticket_landing_confirmed",evidence.included);weak->setProperty("pgn_ticket_landing_audited",evidence.audited);weak->setProperty("pgn_ticket_landing_error",error.left(160));
   weak->update();if(weak->overlay_)weak->overlay_->update();
  });
 }
}
QString MiningTicketProgress::reportTooltipAt(const QPointF& point)const{
 double distance=12.;
 QJsonObject closest;
 for(const auto& value:property("pgn_ticket_report_hits").toJsonArray()){
  const auto hit=value.toObject();
  const auto range=std::hypot(point.x()-hit.value("x").toDouble(),point.y()-hit.value("y").toDouble());
  if(range>=distance)continue;
  distance=range;
  closest=hit;
 }
 if(closest.isEmpty())return {};
 return reportVisualTooltip(closest.value("request").toString(),closest.value("ticket").toString(),
                            closest.value("confirmed").toBool(),closest.value("audited").toBool());
}
bool MiningTicketProgress::event(QEvent* event){
 if(event->type()==QEvent::ToolTip){
  const auto* help=static_cast<QHelpEvent*>(event);
  const auto reportTip=reportTooltipAt(help->pos());
  if(!reportTip.isEmpty()){
   QToolTip::showText(help->globalPos(),reportTip,this);
   setProperty("pgn_ticket_report_tooltip",true);
   return true;
  }
 }
 return QWidget::event(event);
}
void MiningTicketProgress::mouseMoveEvent(QMouseEvent* event){
 pointer_=event->position();QString closest;double distance=12.;
 for(const auto& hit:hits_){const double d=std::hypot(pointer_.x()-hit.point.x(),pointer_.y()-hit.point.y());if(d<distance){distance=d;closest=hit.pair;}}
 const bool showingReport=property("pgn_ticket_report_tooltip").toBool();
 const auto reportTip=reportTooltipAt(pointer_);
 const bool showReport=!reportTip.isEmpty();
 if(showReport){
  QToolTip::showText(event->globalPosition().toPoint(),reportTip,this);
  closest.clear();
 }else if(showingReport){
  QToolTip::hideText();
 }
 if(showReport!=showingReport)setProperty("pgn_ticket_report_tooltip",showReport);
 hovered_=closest;setCursor(hovered_.isEmpty()?Qt::ArrowCursor:Qt::PointingHandCursor);if(overlay_)overlay_->update();
}
void MiningTicketProgress::leaveEvent(QEvent* event){
 if(property("pgn_ticket_report_tooltip").toBool()){QToolTip::hideText();setProperty("pgn_ticket_report_tooltip",false);}
 hovered_.clear();unsetCursor();if(overlay_)overlay_->update();QWidget::leaveEvent(event);}
void MiningTicketProgress::mousePressEvent(QMouseEvent* event){
 if(event->button()!=Qt::LeftButton){QWidget::mousePressEvent(event);return;}
 mouseMoveEvent(event);if(hovered_.isEmpty()||!results_)return;
 if(auto* table=results_->findChild<QTableWidget*>("pgn-results-best"))for(int row=0;row<table->rowCount();++row){
  const auto* item=table->item(row,0);if(!item||item->data(Qt::UserRole).toString()!=hovered_)continue;
  results_->setProperty("pgn_best_selected_pair",hovered_);table->setCurrentCell(row,0);table->selectRow(row);pulsed_=hovered_;pulsedAt_=clock_.elapsed();if(overlay_)overlay_->update();break;
 }
}

}
