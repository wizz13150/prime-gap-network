#pragma once
#include "ui/gap_flow_model.h"
#include "ui/rail_motion.h"
#include "ui/mining_cycle_progress.h"
#include "ui/mining_startup_steps.h"
#include "ui/resource_flow_activity.h"
#include <QElapsedTimer>
#include <QPointer>
#include <QTimer>
#include <QPixmap>
#include <QWidget>
#include <QMouseEvent>
#include <functional>
#include <optional>

class QPainter;
namespace pgn::ui {
class GapFlowOverlay;
class MiningTicketProgress final:public QWidget {
public:
 explicit MiningTicketProgress(QWidget* parent=nullptr);
 ~MiningTicketProgress()override;
 void present(const QJsonObject&);
 QString workSource()const{return workSource_;}
 bool selectWorkSource(const QString&);
 QJsonObject workFrame(const QString& source)const{return workViews_.value(source).frame;}
 QStringList workSources()const{return workViews_.keys();}
 // Where each graphics card stands in its cycle, the chosen one and the others alike.
 struct CardWork {QJsonObject frame;std::optional<double> progress,eta;QJsonArray audits;};
 QVector<CardWork> cardWorks()const;
 void setOwnCard(bool);  // a computer without a card of its own keeps no line for it beside those of the other computers
 void forgetWorkSource(const QString&);  // a card that is not here any more
 std::function<void(const QJsonObject&)> onWorkSelected;
 std::function<void(const QJsonObject&)> onWorkBeside;  // a card at work that is not the selected one
 void presentResourceActivity(const QString&,const QJsonObject&,bool connected);
 void bindSourceCanvas(QWidget*);
 void bindResultsView(QWidget*);
 using TicketLookup=std::function<void(const QString&,std::function<void(QJsonObject,QString)>)>;
 void bindTicketLookup(TicketLookup);
 using AuditLookup=std::function<void(const QJsonArray&,std::function<void(QJsonObject,QString)>)>;
 void bindAuditLookup(AuditLookup);
 using LegacyAuditLookup=std::function<void(const QJsonObject&,std::function<void(QJsonObject,QString)>)>;
 void bindLegacyAuditLookup(LegacyAuditLookup);
 void setRecordEligibility(const QJsonArray&);
protected:
 bool event(QEvent*)override;
 void paintEvent(QPaintEvent*)override;
 void mouseMoveEvent(QMouseEvent*)override;
 void mousePressEvent(QMouseEvent*)override;
 void leaveEvent(QEvent*)override;
private:
 friend class GapFlowOverlay;
 QJsonObject frame_;GapFlowModel flow_;QTimer timer_;QElapsedTimer clock_;
 struct WorkView {QJsonObject frame;GapFlowModel flow;MiningCycleHistory cycle;};
 QMap<QString,WorkView> workViews_;QString workSource_{"GPU"};
 void applyFrame(const QJsonObject&);
 void updateWorkHeight();
 QStringList worksBeside()const;
 QJsonObject cycleFrame()const;
 bool ownCard_{true};
 void paintConcurrentWork(QPainter&);
 ResourceFlowActivity resourceActivity_;
 MiningCycleHistory cycleHistory_;
 QPointer<QWidget> canvas_,results_;QPointer<GapFlowOverlay> overlay_;
 struct Hit {QString pair;QPointF point;};
 QVector<Hit> hits_;QString hovered_,pulsed_;QPointF pointer_;qint64 pulsedAt_{};
 struct Landing {QString ticket,request;bool checking{},confirmed{};qint64 nextCheck{};QString block,animatedBlock;
     bool complete{},audited{},old{};qint64 toldFrom{};qint64 born{},approvedAt{-1},visualAt{-1},blockAt{-1};quint64 query{};};
 QVector<Landing> landings_;TicketLookup lookup_;
 quint64 lookupGeneration_{},activeLookup_{};qint64 nextLookupAt_{};bool lookupBusy_{};
 bool workMarksActive(qint64)const;
 void pollLandings();
 void pollAuditVerdicts();
 AuditLookup auditLookup_;
 LegacyAuditLookup legacyAuditLookup_;
 QJsonObject legacyAuditScope_,legacyAuditSnapshot_;
 QJsonArray legacyAuditWatch_;
 QJsonArray auditRequests_,auditVerdicts_;
 qint64 nextAuditLookupAt_{},nextAuditRequestScanAt_{};
 quint64 auditBinding_{},legacyAuditGeneration_{};
 bool auditLookupBusy_{};
 QString reportTooltipAt(const QPointF& point)const;
 // Seconds of motion: advances only while running, so a stop freezes the
 // scene in place instead of resetting it to time zero.
 struct MotionClock {
  qint64 total{},last{-1};
  double advance(qint64 now,bool running){
   if(running&&last>=0)total+=std::max<qint64>(0,now-last);
   last=running?now:-1;
   return total/1000.;
  }
 };
 MotionClock railBeat_,flowBeat_;
 // The field and the track, kept drawn: the gaps fly over them thirty times a second.
 void draw(QPainter&);
 double pressure(qint64)const;
 QPixmap strip_;bool stripStale_{true};
 QPixmap fieldPicture_;QColor fieldAccent_;double fieldPressure_{},fieldBeat_{-1};qint64 fieldAt_{};
 // Task CH: the real startup steps, observed between the request and the first GPU speed.
 StartupEpisode startup_;qint64 canvasPulseAt_{-1};
 StartupView observeStartup();
 // The movements Alex chose for the rail, 24 Dec 2026 (rail_motion.h).
 TicketSteps steps_;QPointer<GoldFound> gold_;QStringList goldSeen_;
 void showGold(const GapFlowModel&);
 QRectF bar()const;
 void ensureOverlay();
};
}
