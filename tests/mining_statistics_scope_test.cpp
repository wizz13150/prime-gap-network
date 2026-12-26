#include "ui/mining_results_view.h"
#include <QApplication>
#include <QEventLoop>
#include <QGroupBox>
#include <QJsonArray>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>
static void need(bool b,const char* text){if(!b)throw std::runtime_error(text);}
static void settle(QWidget* v){for(int n=0;n<8;++n)QApplication::processEvents();v->grab();}
static QJsonObject packet(int sequence,int count){
 const QJsonObject stats{{"count_total",QString::number(count)},{"statistics_target",29.0},{"at_or_above_target","0"},{"threshold_counts",QJsonObject{{"954",QString::number(count)}}},{"merit_band_counts",QJsonObject{{"22",QString::number(count)}}}};
 const QJsonObject row{{"lower_prime",QString("150000000000000000%1").arg(sequence,3,10,QChar('0'))},{"upper_prime","150000000000000001051"},{"gap",1050},{"merit","22.5"}};
 return {{"schema","PGN_HORIZON_MINING_VIEW_V1"},{"genesis",QString(64,'a')},{"stream_id","statistics-real-widget-fixture"},{"ticket_id",QString(64,QChar('b'+sequence))},{"request_id",QString(64,QChar('e'+sequence))},{"local_sequence",sequence},{"work_role","search"},{"phase","Searching"},{"positions","1000"},{"tests","100"},{"compute_time_ns","10000000"},{"compute_epoch","fixture-clock"},{"start","150000000000000000000"},{"end","150000200000000000000"},{"minimum_gap",954},{"bits",68},{"target_merit",29.0},{"scopes",QJsonObject{{"ticket",QJsonObject{{"statistics",stats},{"best",QJsonArray{row}},{"recent",QJsonArray{row}}}}}}};
}
// A picture of the panel with the figures of a real miner, in a session of two Gold targets, for the eye: PGN_STATISTICS_PICTURE=<file.png>.
static void picture(const QString& file){
 const auto real=[](int sequence,double tickets,double luck,double target){
  const auto whole=[&](double each){return qint64(each*tickets*luck+.5);};const auto n=[&](double each){return QString::number(whole(each));};
  // The archive refuses histograms that do not add up to the count: the largest class takes the rest.
  const auto low=whole(527.2)-whole(110.1)-whole(35.9)-whole(12.3)-whole(4)-whole(1.4)-whole(.31)-whole(.27),ordinary=whole(527.2)-whole(.27)-whole(.58)-whole(1.8)-whole(5.5);
  auto p=packet(sequence,1);p.insert("target_merit",target);p.insert("positions",QString::number(qint64(2.5e14*tickets)));p.insert("minimum_gap",976);
  const QJsonObject stats{{"count_total",n(527.2)},{"statistics_target",target},{"at_or_above_target",n(.27)},
   {"threshold_counts",QJsonObject{{"976",n(527.2)},{"1000",n(295.6)},{"1100",n(26.5)},{"1200",n(2.45)},{"1300",n(.2)},{"1400",n(.017)},{"1500","0"}}},
   {"merit_band_counts",QJsonObject{{"21",QString::number(low)},{"22",n(110.1)},{"23",n(35.9)},{"24",n(12.3)},{"25",n(4)},{"26",n(1.4)},{"27",n(.31)}}},{"rosette_counts",QJsonObject{{"gold",n(.27)},{"silver",n(.58)},{"bronze",n(1.8)},{"rust",n(5.5)},{"ordinary",QString::number(ordinary)}}}};
  auto scopes=p.value("scopes").toObject();auto ticket=scopes.value("ticket").toObject();ticket.insert("statistics",stats);scopes.insert("ticket",ticket);p.insert("scopes",scopes);return p;};
 QTemporaryDir dir;auto view=std::unique_ptr<QWidget>(pgn::ui::createMiningResultsView(dir.path()));view->show();pgn::ui::presentMiningTicketData(view.get(),real(1,1552,1,27.5));settle(view.get());
 view.reset();view.reset(pgn::ui::createMiningResultsView(dir.path()));view->resize(1500,430);view->show();pgn::ui::presentMiningTicketData(view.get(),real(2,2,1.1,28.));pgn::ui::presentMiningTicketData(view.get(),real(3,1,.7,27.5));settle(view.get());
 QEventLoop rest;QTimer::singleShot(2500,&rest,&QEventLoop::quit);rest.exec();  // at rest, the counts have stopped growing
 need(view->grab().save(file),"The picture was not written");
}
int main(int argc,char** argv){
 QApplication app(argc,argv);QCoreApplication::setOrganizationName("PGN-QA");QCoreApplication::setApplicationName("statistics-scope155");QStandardPaths::setTestModeEnabled(true);QTemporaryDir dir;if(!dir.isValid())return 2;QSettings::setDefaultFormat(QSettings::IniFormat);QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
 QSettings().setValue("mining/statisticsScope","history");
 QSettings().setValue("mining/summaryHistory",true);
 try{
  if(qEnvironmentVariableIsSet("PGN_STATISTICS_PICTURE")){picture(qEnvironmentVariable("PGN_STATISTICS_PICTURE"));return 0;}
  auto view=std::unique_ptr<QWidget>(pgn::ui::createMiningResultsView(dir.path()));view->resize(1366,700);view->show();
  pgn::ui::presentMiningTicketData(view.get(),packet(1,3));pgn::ui::presentMiningTicketData(view.get(),packet(2,5));settle(view.get());
  auto* gaps=view->findChild<QTableWidget*>("pgn-results-gap-statistics");auto* best=view->findChild<QTableWidget*>("pgn-results-best");auto* summary=view->findChild<QWidget*>("pgn-session-statistics");need(gaps&&best&&summary,"Actual statistics widgets absent");
  auto* session=view->findChild<QPushButton*>("pgn-summary-session");need(session&&session->isChecked(),"Session must open selected despite a saved History scope");
  need(gaps->rowCount()>0&&gaps->item(0,1)->text()=="8","Session selected but histogram still shows only the current ticket");
  need(summary->property("pgn_summary_statistics").toJsonObject().value("ticket_count").toString()=="2","Summary and histogram do not describe the same two tickets");
  auto* cell=best->item(0,0);const auto identity=cell->data(Qt::UserRole);best->setCurrentCell(0,0);auto* ticket=view->findChild<QPushButton*>("pgn-summary-ticket");auto* history=view->findChild<QPushButton*>("pgn-summary-history");need(ticket&&history,"Explicit ticket/history scopes absent");
  ticket->click();settle(view.get());need(gaps->item(0,1)->text()=="5","Ticket scope is not the current ticket");
  need(summary->property("pgn_summary_statistics").toJsonObject().value("positions").toString()=="1000","Ticket numeric summary has no live positions");
  history->click();settle(view.get());need(gaps->item(0,1)->text()=="8","History scope lost an earlier ticket");
  need(best->item(0,0)==cell&&cell->data(Qt::UserRole)==identity&&best->currentItem()==cell,"Statistics scope changed the live Best model or selection");
  for(auto size:{QSize(800,320),QSize(1366,700),QSize(1920,900)}){view->resize(size);settle(view.get());for(auto* button:{ticket,session,history})need(button->isVisible()&&button->width()>20,"A statistics scope button disappeared");}
  view.reset();view.reset(pgn::ui::createMiningResultsView(dir.path()));view->resize(1366,700);view->show();pgn::ui::presentMiningTicketData(view.get(),packet(3,7));settle(view.get());
  gaps=view->findChild<QTableWidget*>("pgn-results-gap-statistics");
  session=view->findChild<QPushButton*>("pgn-summary-session");
  need(session->isChecked()&&gaps->item(0,1)->text()=="7","Restart must open the current Session");
  history=view->findChild<QPushButton*>("pgn-summary-history");history->click();settle(view.get());
  need(gaps->item(0,1)->text()=="15","Selecting History after restart must recover all three ticket counts");
  session=view->findChild<QPushButton*>("pgn-summary-session");session->click();settle(view.get());need(gaps->item(0,1)->text()=="7","A fresh session included an earlier process session");
  // A native engine update changes the source directory and its stream hash.
  // The legacy History archive must retain 15 and accept new stream's 11 once.
  auto moved=packet(4,11);moved.insert("stream_id","new-runtime-root");moved.insert("local_sequence",1);
  pgn::ui::presentMiningTicketData(view.get(),moved);settle(view.get());
  history=view->findChild<QPushButton*>("pgn-summary-history");history->click();settle(view.get());
  need(gaps->item(0,1)->text()=="26","History froze when runtime source changed");
  pgn::ui::presentMiningTicketData(view.get(),moved);settle(view.get());need(gaps->item(0,1)->text()=="26","Repeated moved source duplicated History");
  pgn::ui::presentMiningTicketData(view.get(),packet(3,7));settle(view.get());need(gaps->item(0,1)->text()=="26","Retired source replay duplicated History");
  // Real progress must update all numeric scopes, not just the histograms.
  auto progress=moved;progress.insert("positions","2000");progress.insert("positions_total","2000");progress.insert("tests","200");progress.insert("compute_time_ns","20000000");progress.insert("phase","Submitting reports");
  auto scopes=progress.value("scopes").toObject(),current=scopes.value("ticket").toObject(),stats=current.value("statistics").toObject();stats.insert("count_total","13");stats.insert("threshold_counts",QJsonObject{{"954","13"}});stats.insert("merit_band_counts",QJsonObject{{"22","13"}});current.insert("statistics",stats);scopes.insert("ticket",current);progress.insert("scopes",scopes);
  pgn::ui::presentMiningTicketData(view.get(),progress);settle(view.get());
  summary=view->findChild<QWidget*>("pgn-session-statistics");ticket=view->findChild<QPushButton*>("pgn-summary-ticket");session=view->findChild<QPushButton*>("pgn-summary-session");
  ticket->click();settle(view.get());need(gaps->item(0,1)->text()=="13","Ticket histogram did not advance");
  auto numeric=summary->property("pgn_summary_statistics").toJsonObject();need(numeric.value("positions").toString()=="2000"&&numeric.value("tests").toString()=="200","Ticket numeric values did not advance");need(numeric.value("completed_tickets").toString()=="1","A complete calculation was lost while its report was submitting");
  session->click();settle(view.get());need(gaps->item(0,1)->text()=="20"&&summary->property("pgn_summary_statistics").toJsonObject().value("positions").toString()=="3000","Session failed to advance after a source transition");
  // The history of this fixture is 28 gaps over 5000 positions: over the 3000 of the session, 16.8 on average.
  need(gaps->item(0,1)->toolTip().contains("Your average over as many positions: 17 (+19 %)"),"Session bars are not compared with the average of this computer");
  need(std::abs(gaps->item(0,1)->data(Qt::UserRole+5).toDouble()-std::log1p(16.8)/std::log(32.))<1e-9,"The average line is not at its place");
  history->click();settle(view.get());need(gaps->item(0,1)->text()=="28"&&summary->property("pgn_summary_statistics").toJsonObject().value("positions").toString()=="5000","History numeric values did not advance");
  need(!gaps->item(0,1)->data(Qt::UserRole+5).isValid()&&!gaps->item(0,1)->toolTip().contains("average"),"History is compared with itself");
  view.reset();view.reset(pgn::ui::createMiningResultsView(dir.path()));view->resize(1366,700);view->show();pgn::ui::presentMiningTicketData(view.get(),progress);settle(view.get());gaps=view->findChild<QTableWidget*>("pgn-results-gap-statistics");
  need(view->findChild<QPushButton*>("pgn-summary-session")->isChecked(),"Restart restored History instead of Session");
  view->findChild<QPushButton*>("pgn-summary-history")->click();settle(view.get());
  need(gaps->item(0,1)->text()=="28","Restart duplicated a migrated source prefix");
  view.reset();
  const QString firstGenesis(64,'a'), secondGenesis(64,'d');
  const auto scopedCount=[&](const QString& genesis,const QJsonObject& frame){
   auto scoped=std::unique_ptr<QWidget>(pgn::ui::createMiningResultsView(dir.path(),nullptr,true,true,genesis));
   pgn::ui::presentMiningTicketData(scoped.get(),frame);
   scoped->findChild<QPushButton*>("pgn-summary-history")->click();
   return scoped->findChild<QWidget*>("pgn-session-statistics")->property("pgn_summary_statistics").toJsonObject()
       .value("statistics").toObject().value("count_total").toVariant().toLongLong();
  };
  auto otherNetwork=packet(2,5);otherNetwork.insert("genesis",secondGenesis);
  need(scopedCount(firstGenesis,packet(1,3))==3,"Old unscoped totals carried into a Gold network");
  need(scopedCount(secondGenesis,otherNetwork)==5,"Two Gold networks shared a history archive");
  need(scopedCount(firstGenesis,packet(1,3))==3,"Reopening the same Gold network lost or duplicated history");
  if(argc>1)need(view->grab().save(QString::fromLocal8Bit(argv[1])),"Scope screenshot could not be saved");
  std::cout<<"PASS actual Qt: ticket/session/history distributions agree with summary; Best identity retained; history across restart and fresh-session separation; three sizes\n";
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
