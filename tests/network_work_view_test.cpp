#include "header_fit.h"
#include "ui/network_work_view.h"
#include "ui/panel_style.h"
#include "ui/render/horizon_workspace_style.h"
#include <QDir>
#include <QEventLoop>
#include <QScrollBar>
#include <QTimer>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <QTreeWidgetItemIterator>
using pgn::ui::NetworkWorkView;
int main(int argc,char** argv){QApplication app(argc,argv);app.setStyleSheet(pgn::ui::dataPanelStyle());int checks=0;const auto need=[&](bool b,const char* why){++checks;if(!b)throw std::runtime_error(why);};try{
 QJsonArray leases,reports,audits;for(int i=1;i<=100;++i){const auto id=QString::number(i,16).rightJustified(64,'0');leases.append(QJsonObject{{"request",id},{"ticket_number",QString::number(i)},{"start","150000000000000000000"},{"end","150000200000000000000"},{"state","reported"},{"issued",i},{"report_root",QString(64,'c')}});reports.append(QJsonObject{{"request_id",id},{"report_root",QString(64,'c')},{"block",QString(64,'d')},{"height",120}});audits.append(QJsonObject{{"request_id",id},{"jobs",QJsonArray{QJsonObject{{"slot",0},{"attempt",0},{"state","assigned"}}}}});}
 QJsonObject page{{"leases",leases},{"reports",reports},{"audits",audits},{"genesis",QString(64,'a')},{"bestblockhash",QString(64,'b')},{"height",150},{"active_lease_count",100}};int pageReads=0,detailReads=0;QString error;
 NetworkWorkView view([&](int,NetworkWorkView::Result consume){++pageReads;consume(page,error);},[&](const QString&,NetworkWorkView::Result consume){++detailReads;consume({},"Unexpected per-ticket RPC");});view.resize(1280,800);view.show();app.processEvents();
 auto* table=view.findChild<QTableWidget*>("pgn-network-ticket-table");auto* tree=view.findChild<QTreeWidget*>();QPushButton* refresh=nullptr;for(auto* b:view.findChildren<QPushButton*>())if(b->text()=="Refresh")refresh=b;need(table&&tree&&refresh,"real work controls");need(table->selectedItems().isEmpty()&&table->verticalScrollBar()->value()==0&&view.property("pgn_selected_ticket_evidence").toJsonObject().isEmpty(),"the table opens with a ticket chosen for the reader");table->selectRow(0);app.processEvents();need(table->rowCount()==100,"100 real widget rows");
 for(const int width:{1100,1380,1920}){view.resize(width,800);for(int n=0;n<8;++n)app.processEvents();const auto cut=width<1200?cutTitles(table->horizontalHeader()):cutTitlesOn(&view);if(!cut.isEmpty()){std::cerr<<width<<": "<<cut.toStdString()<<"\n";for(int c=0;c<table->columnCount();++c)if(!table->isColumnHidden(c))std::cerr<<table->horizontalHeaderItem(c)->text().toStdString()<<"="<<table->columnWidth(c)<<" ";std::cerr<<"\n";}need(cut.isEmpty(),"a title of tab 02 is cut");}
 view.resize(1280,800);app.processEvents();
 // Report submission and mining lease times describe different events.
 auto timed=leases[0].toObject();
 const qint64 issuedAt=1796528072, expiresAt=1796531672, reportedAt=1796552755;
 timed.insert("issued_time",issuedAt);timed.insert("deadline_time",expiresAt);
 timed.insert("reported_time",reportedAt);timed.insert("report_deadline_time",reportedAt+3600);
 timed.insert("deadline_clock","issuer_time");
 leases[0]=timed;page.insert("leases",leases);refresh->click();app.processEvents();
 need(table->item(0,5)->text()==pgn::ui::computeLeaseIssuedText(timed),"submitted row shows original issue time");
 need(table->item(0,6)->text()==QDateTime::fromSecsSinceEpoch(expiresAt).toString("yyyy-MM-dd HH:mm"),"submitted row shows its ticket hour, issue + 1 h");
 {// One deadline per ticket: one hour after its issue. The report does not move it; past it, a ticket
  // in a block or closed still shows that hour, in the column and in the details (Alex, 10 Dec 2026).
  auto ticket=timed;ticket.insert("report_root",QString(64,'d'));ticket.insert("compute_deadline_source","issuer_hour");
  ticket.insert("audit_deadline_time",expiresAt);ticket.insert("report_deadline_time",expiresAt);
  leases[0]=ticket;page.insert("leases",leases);refresh->click();app.processEvents();
  need(table->item(0,6)->text()==QDateTime::fromSecsSinceEpoch(expiresAt).toString("yyyy-MM-dd HH:mm"),"the report moved the ticket's hour");
  need(pgn::ui::ticketDeadlineDetailText(ticket)==table->item(0,6)->text(),"details and column show different deadlines");
  need(detailReads==0&&view.property("pgn_selected_ticket_evidence").toJsonObject().isEmpty(),
       "different report root must retire evidence without issuing an ambiguous lookup");
  ticket.insert("ticket_in_block",true);leases[0]=ticket;page.insert("leases",leases);refresh->click();app.processEvents();
  need(table->item(0,6)->text()==QDateTime::fromSecsSinceEpoch(expiresAt).toString("yyyy-MM-dd HH:mm")&&pgn::ui::ticketDeadlineDetailText(ticket)==QDateTime::fromSecsSinceEpoch(expiresAt).toString("yyyy-MM-dd HH:mm"),"a ticket in a block still shows its hour (Alex, 10 Dec)");
  ticket.remove("ticket_in_block");ticket.insert("ticket_closed",true);leases[0]=ticket;page.insert("leases",leases);refresh->click();app.processEvents();
  need(table->item(0,6)->text()==QDateTime::fromSecsSinceEpoch(expiresAt).toString("yyyy-MM-dd HH:mm")&&pgn::ui::ticketDeadlineDetailText(ticket)==QDateTime::fromSecsSinceEpoch(expiresAt).toString("yyyy-MM-dd HH:mm"),"a closed ticket still shows its hour");
  leases[0]=timed;page.insert("leases",leases);refresh->click();app.processEvents();}
 need(table->item(1,5)->text()=="Ledger record 2","historical issue height is labelled");
 need(table->item(1,6)->text()=="—","absent hour is never invented");
 {// A ticket that gave one Gold or more, whatever its miner, carries tab 01's Gold rosette. Its tooltip names the blocks
  // found and never the block that settled the report (Alex, 18 Dec 2026: ticket 290 found 112, 173 and 176, settled 120).
  const auto rowOf=[&](const QString& number){for(int r=0;r<table->rowCount();++r)if(table->item(r,0)&&table->item(r,0)->text()=="Ticket "+number)return r;return -1;};
  const auto original=reports[2].toObject();auto gold=original;gold.insert("gold",true);gold.insert("miner_script","0014"+QString(40,'e'));
  reports[2]=gold;page.insert("reports",reports);refresh->click();app.processEvents();
  int r3=rowOf("3"),r4=rowOf("4");need(r3>=0&&r4>=0,"tickets 3 and 4 are shown");
  need(dynamic_cast<pgn::ui::GapRosetteDelegate*>(table->itemDelegateForColumn(0))&&table->iconSize()==QSize(17,20),"the ticket column uses tab 01's rosette delegate and badge size");
  need(table->item(r3,0)->text()=="Ticket 3"&&!table->item(r3,7)->icon().isNull()&&table->item(r3,0)->data(Qt::AccessibleDescriptionRole).toString()=="Gold","a Gold ticket of another miner carries the rosette");
  need(table->item(r3,0)->toolTip().startsWith("Gold\nExact request: ")&&!table->item(r3,0)->toolTip().contains("block 120"),"without the blocks found, the rosette names no block, never the settling one");
  need(table->item(r4,7)->icon().isNull()&&table->item(r4,0)->data(Qt::AccessibleDescriptionRole).toString().isEmpty()&&table->item(r4,0)->toolTip().startsWith("Exact request: "),"an ordinary ticket has no rosette");
  gold.insert("gold_blocks",QJsonArray{176,112,173,112});reports[2]=gold;page.insert("reports",reports);refresh->click();app.processEvents();r3=rowOf("3");
  need(table->item(r3,0)->toolTip().startsWith(QString::fromUtf8("Gold → blocks 112, 173, 176\nExact request: ")),"several Golds list their blocks once, in chain order");
  gold.insert("gold_blocks",QJsonArray{112});reports[2]=gold;page.insert("reports",reports);refresh->click();app.processEvents();r3=rowOf("3");
  need(table->item(r3,0)->toolTip().startsWith(QString::fromUtf8("Gold → block 112\nExact request: "))&&table->item(r3,0)->data(Qt::AccessibleDescriptionRole).toString()==QString::fromUtf8("Gold → block 112"),"one Gold names its block");
  gold.insert("gold",false);reports[2]=gold;page.insert("reports",reports);refresh->click();app.processEvents();r3=rowOf("3");
  need(table->item(r3,7)->icon().isNull()&&table->item(r3,0)->data(Qt::AccessibleDescriptionRole).toString().isEmpty()&&!table->item(r3,0)->toolTip().startsWith("Gold"),"a report that is no Gold loses the rosette");
  reports[2]=original;page.insert("reports",reports);refresh->click();app.processEvents();}
 {// A settled ticket whose issuer gave no time shows the record it was issued by, never "Unavailable".
  const auto originalLease=leases[1].toObject(),originalReport=reports[1].toObject();
  auto settled=originalLease;settled.remove("issued");settled.insert("settlement_height",140);
  auto report=originalReport;report.insert("commitment_height",133);
  leases[1]=settled;reports[1]=report;page.insert("leases",leases);page.insert("reports",reports);refresh->click();app.processEvents();
  need(table->item(1,5)->text()=="—","a settled ticket without its issue time shows its report's record");
  need(table->item(1,5)->toolTip().contains("issued by ledger record 133 at the latest"),"the Issued cell explains the record");
  report.remove("commitment_height");reports[1]=report;page.insert("reports",reports);refresh->click();app.processEvents();
  need(table->item(1,5)->text()=="—","a settled ticket falls back to its settlement record");
  settled.insert("issued_time",issuedAt);leases[1]=settled;page.insert("leases",leases);refresh->click();app.processEvents();
  need(table->item(1,5)->text()==pgn::ui::computeLeaseIssuedText(settled),"an issue time kept by the issuer wins");
  leases[1]=originalLease;reports[1]=originalReport;page.insert("leases",leases);page.insert("reports",reports);
  refresh->click();app.processEvents();need(table->item(1,5)->text()=="Ledger record 2","the page came back to its rows");
 }
 {// The tickets of one block show their hours in order, newest first, and never leave their block; one of unknown
  // hour comes last (Alex, 20 Dec 2026: 17:04, then 17:05, then 17:01).
  const auto original=leases;const qint64 hours[]{300,500,0,400,900,100};const int blocks[]{140,140,140,140,139,139};
  for(int i=0;i<6;++i){auto row=leases[i].toObject();row.remove("issued");row.insert("settlement_height",blocks[i]);if(hours[i])row.insert("issued_time",issuedAt+hours[i]);leases[i]=row;}
  page.insert("leases",leases);refresh->click();app.processEvents();
  QStringList order;for(int i=0;i<7;++i)order<<table->item(i,0)->text();
  need(order==QStringList{"Ticket 2","Ticket 4","Ticket 1","Ticket 3","Ticket 5","Ticket 6","Ticket 7"},"hours in order inside each block, the blocks in chain order");
  leases=original;page.insert("leases",leases);refresh->click();app.processEvents();need(table->item(0,0)->text()=="Ticket 1"&&table->item(1,0)->text()=="Ticket 2","the page came back to its order");
 }
 {// The waiting tickets are one list too, whatever their colour: a report awaiting its audits stood under older blue
  // rows (ticket 1844, 19:24 under 19:10, 20 Dec 2026). Without an issue hour, the hour of the report counts.
  const auto original=leases;const qint64 hours[]{500,300,100,400,0,900};
  for(int i=0;i<6;++i){auto row=leases[i].toObject();row.remove("issued");row.remove("settlement_height");
   if(i<5)row.insert("source","gateway_pending");else row.insert("settlement_height",140);
   if(hours[i])row.insert("issued_time",issuedAt+hours[i]);else{row.remove("issued_time");row.insert("reported_time",issuedAt+200);}leases[i]=row;}
  page.insert("leases",leases);refresh->click();app.processEvents();
  QStringList order;for(int i=0;i<6;++i)order<<table->item(i,0)->text();
  need(order==QStringList{"Ticket 1","Ticket 4","Ticket 2","Ticket 5","Ticket 3","Ticket 6"},"the waiting tickets stand by issue hour, above the settled ones");
  // 22:50: a waiting ticket of another source (no gateway mark) still takes its hour among the waiting ones.
  {auto row=leases[1].toObject();row.insert("source","chain");leases[1]=row;}
  page.insert("leases",leases);refresh->click();app.processEvents();
  order.clear();for(int i=0;i<6;++i)order<<table->item(i,0)->text();
  need(order==QStringList{"Ticket 1","Ticket 4","Ticket 2","Ticket 5","Ticket 3","Ticket 6"},"every unsettled ticket, whatever its source, stands by issue hour above the settled ones (Alex 20 Dec 22:50)");
  leases=original;page.insert("leases",leases);refresh->click();app.processEvents();
 }
 auto* header=table->horizontalHeader();
 const auto clickTicketHeader=[&]{
  auto* target=header->viewport();
  const QPoint position(header->sectionViewportPosition(0)+header->sectionSize(0)/2,target->height()/2);
  for(const auto type:{QEvent::MouseButtonPress,QEvent::MouseButtonRelease}){
   QMouseEvent click(type,position,target->mapToGlobal(position),Qt::LeftButton,
                    type==QEvent::MouseButtonPress?Qt::LeftButton:Qt::NoButton,Qt::NoModifier);
   QApplication::sendEvent(target,&click);
  }
  app.processEvents();
 };
 need(header->sortIndicatorSection()==-1,"work page starts in network order");
 clickTicketHeader();clickTicketHeader();
 need(header->sortIndicatorSection()==0&&table->item(0,0)->text()=="Ticket 100","ticket column sorts descending");
 clickTicketHeader();
 need(header->sortIndicatorSection()==-1&&table->item(0,0)->text()=="Ticket 1","clearing sort restores network order");
 for(int i=0;i<100;++i){table->setCurrentCell(i,0);table->selectRow(i);app.processEvents();const auto selected=view.property("pgn_selected_ticket_evidence").toJsonObject();need(selected.value("leases").toArray().size()==1,"page projection owns exactly one lease");need(selected.value("reports").toArray().size()==1&&selected.value("audits").toArray().size()==1,"matching report/audit projected from same page");need(selected.value("leases").toArray().first().toObject().value("request")==leases[i].toObject().value("request"),"selected identity exact");need(selected.value("bestblockhash")==page.value("bestblockhash"),"one coherent tip");}
 need(detailReads==0,"all100 page selections immediate without extra detail RPC");
 auto named=audits[99].toObject();named.insert("public_attribution",QJsonObject{{"schema","PGN_PUBLIC_ATTRIBUTION_V1"},{"name","Alice"}});audits[99]=named;page.insert("audits",audits);page.insert("bestblockhash",QString(64,'9'));refresh->click();app.processEvents();bool sawName=false,sawOwner=false;for(int i=0;i<tree->topLevelItemCount();++i){const auto* item=tree->topLevelItem(i);if(item->text(0)=="Public discoverer name")sawName=item->text(1)=="Alice";if(item->text(0)=="Owner signing script")sawOwner=true;}need(sawName&&sawOwner,"public name shown beside retained signing identity");
 auto* cell=table->item(99,0);auto* evidence=tree->topLevelItem(0);const auto rebuilds=view.property("pgn_ticket_detail_rebuilds").toInt();page.insert("height",151);page.insert("bestblockhash",QString(64,'e'));refresh->click();app.processEvents();
 need(table->item(99,0)==cell&&tree->topLevelItem(0)==evidence,"anchor-only refresh keeps actual row and evidence objects");need(view.property("pgn_ticket_detail_rebuilds").toInt()==rebuilds,"anchor-only refresh does not rebuild detail tree");need(table->currentRow()==99,"selection preserved");need(view.property("pgn_selected_ticket_evidence").toJsonObject().value("height")==151,"anchor metadata still advances");
 for(int n=0;n<3;++n){page.insert("height",152+n);refresh->click();app.processEvents();need(tree->topLevelItem(0)==evidence&&table->item(99,0)==cell,"repeated clock-only refresh stable");}
 auto changedLease=leases[99].toObject();changedLease.insert("audited",true);leases[99]=changedLease;page.insert("leases",leases);auto changed=audits[99].toObject();changed.insert("audited",true);auto jobs=changed.value("jobs").toArray();auto job=jobs[0].toObject();job.insert("state","passed");jobs[0]=job;changed.insert("jobs",jobs);audits[99]=changed;page.insert("audits",audits);page.insert("bestblockhash",QString(64,'f'));refresh->click();app.processEvents();need(table->item(99,0)==cell,"real data delta updates existing row");need(table->item(99,4)->text()=="Passed","stage genuinely updated");need(view.property("pgn_ticket_detail_rebuilds").toInt()==rebuilds+1,"real audit delta rebuilds details once");
 const auto tableGeometry=table->geometry();const auto treeGeometry=tree->geometry();
 error="Injected Core transport loss";evidence=tree->topLevelItem(0);refresh->click();app.processEvents();need(table->rowCount()==100&&tree->topLevelItem(0)==evidence,"transport failure retains verified content");need(detailReads==0,"no hidden per-row RPC fallback");need(table->geometry()==tableGeometry&&tree->geometry()==treeGeometry,"transport status never shifts table or evidence geometry");auto* status=view.findChild<QLabel*>("pgn-network-work-status");need(status&&!status->isVisible()&&status->toolTip()==error,"duplicate orange status stays hidden while complete failure remains diagnostic");error="A long Core transport failure "+QString(400,'x');refresh->click();app.processEvents();need(table->geometry()==tableGeometry&&tree->geometry()==treeGeometry,"long failure stays in the same fixed command row");
 QJsonObject thin=page;thin.insert("reports",QJsonArray{});thin.insert("audits",QJsonArray{});int thinReads=0;
 NetworkWorkView missing([&](int,NetworkWorkView::Result done){done(thin,{});},[](const QString&,NetworkWorkView::Result done){done({},"Unavailable");});
 missing.resize(1280,800);missing.show();app.processEvents();
 auto* missingTable=missing.findChild<QTableWidget*>("pgn-network-ticket-table");need(missingTable->item(0,4)->text()=="Status unavailable","omitted audit arrays must never become a false awaiting verdict");
 {// RT: a local report can precede both its block and the first audit.
  auto lease=timed;
  const auto id=lease.value("request").toString(), owner="0014"+QString(40,'a');
  lease.insert("source","gateway_pending");lease.insert("miner_script",owner);
  const auto physical=QString(64,'f');
  lease.insert("ticket_request",physical);lease.insert("state","report_submitted");
  lease.insert("report_staged",true);lease.insert("reported_time",issuedAt+75);
  lease.insert("compute_deadline_source","issuer_hour");
  QJsonObject observation{{"request_id",id},{"ticket_request",physical},{"report_root",lease.value("report_root")},{"miner_script",owner},
                          {"source","gateway_pending"},{"scientific_accepted",false}};
  QJsonObject local=page;local.insert("active_lease_count",1);
  local.insert("leases",QJsonArray{lease});local.insert("reports",QJsonArray{observation});local.insert("audits",QJsonArray{});
  int reads=0;
  NetworkWorkView staged([&](int,NetworkWorkView::Result done){done(local,{});},
                         [&](const QString&,NetworkWorkView::Result done){++reads;done({},"Unavailable");});
  staged.resize(1280,800);staged.show();app.processEvents();
  auto* rows=staged.findChild<QTableWidget*>("pgn-network-ticket-table");
  auto* fields=staged.findChild<QTreeWidget*>("pgn-network-ticket-evidence");
  QPushButton *reload=nullptr,*open=nullptr;
  for(auto* button:staged.findChildren<QPushButton*>()){
   if(button->text()=="Refresh")reload=button;
   if(button->text()=="Open block")open=button;
  }
  need(rows&&fields&&reload&&open&&rows->rowCount()==1,"staged ticket controls");
  const auto stage=[&](){return rows->item(0,4)->text();};
  need(!open->isEnabled()&&open->toolTip().startsWith("Choose a ticket"),"Open block says what it waits for");
  need(stage()=="Awaiting audits","a finished ticket is orange at once: its audits are available");
  for(int col:{2,3})need(rows->item(0,col)->data(Qt::UserRole+2)=="awaiting","a finished ticket's audit dots are orange: available");
  need(rows->item(0,5)->text()==pgn::ui::computeLeaseIssuedText(lease)&&
       rows->item(0,6)->text()==QDateTime::fromSecsSinceEpoch(expiresAt).toString("yyyy-MM-dd HH:mm"),"submission preserves the signed ticket hour");
  rows->setCurrentCell(0,0);rows->selectRow(0);app.processEvents();
  const auto field=[&](const QString& name){
   for(int i=0;i<fields->topLevelItemCount();++i)
    if(auto* item=fields->topLevelItem(i);item->text(0)==name)return item->text(1);
   return QString{};
  };
  need(open->toolTip().contains("waits for its block"),"a report without a block says so on the button");
  need(!reads&&!open->isEnabled()&&field("Report status")=="Awaiting audits","atomic page suffices without a block");
  need(field("Report received (local)")==QDateTime::fromSecsSinceEpoch(issuedAt+75).toString("yyyy-MM-dd HH:mm:ss"),
       "display the recorded receipt time separately");
  // The evidence panel breaks long proofs over several lines.
  need(field("Immutable report root").remove(QChar(0x200B))==lease.value("report_root").toString(),"staged report root");
  need(field("Report confirmation").isEmpty()&&
       field("Report commitment").isEmpty()&&field("Audit verdict").isEmpty(),"no invented height, confirmation or verdict");
  const auto show=[&](QJsonObject ticket,QJsonArray observations,QJsonArray jobs=QJsonArray{}){
   local.insert("leases",QJsonArray{ticket});local.insert("reports",observations);local.insert("audits",jobs);
   reload->click();app.processEvents();
  };
  auto exact=lease, echoed=observation;exact.insert("request",physical);echoed.insert("request_id",physical);
  show(exact,{echoed});need(stage()=="Awaiting audits","exact lookup can echo the physical request");
  auto minimal=observation;minimal.remove("ticket_request");show(lease,{minimal});
  need(stage()=="Awaiting audits","an observation may use only the display key");
  auto other=observation;other.insert("ticket_request",QString(64,'e'));show(lease,{other});
  need(stage()=="Status unavailable","wrong physical ticket cannot qualify");
  auto old=lease;old.remove("report_staged");show(old,{observation});
  need(stage()=="Status unavailable","a legacy response alone cannot establish local submission");
  show(lease,{});need(stage()=="Status unavailable","a flag without an observation does not suffice");
  for(const auto* key:{"report_root","miner_script","request_id","source","scientific_accepted"}){
   auto partial=observation;partial.remove(key);show(lease,{partial});
   need(stage()=="Status unavailable","incomplete staged observation must not qualify");
  }
  auto different=observation;different.insert("miner_script","0014"+QString(40,'b'));show(lease,{different});
  need(stage()=="Status unavailable","another owner's report cannot qualify");
  auto included=observation;included.insert("commitment_block",QString(64,'a'));included.insert("commitment_height",146);
  show(lease,{included});need(stage()=="Status unavailable","a commitment overrides a stale local flag");
  show(lease,{included},{QJsonObject{{"request_id",id},{"jobs",QJsonArray{}},{"audited",false}}});
  need(stage()=="Awaiting audits","real audit record supersedes staged display");
 }
 auto batch=thin;batch.insert("audits",audits);
 NetworkWorkView batched([&](int,NetworkWorkView::Result done){done(batch,{});},[](const QString&,NetworkWorkView::Result done){done({},"Detail omitted");});
 batched.resize(1280,800);batched.show();app.processEvents();
 auto* batchedTable=batched.findChild<QTableWidget*>("pgn-network-ticket-table");need(batchedTable->item(99,4)->text()=="Passed","batched audit state overrides stale submitted lease state without report details");need(batchedTable->item(0,4)->text()=="Audits assigned","batched audit assignment and passed rows remain distinct");
 need(batchedTable->item(0,4)->foreground().color()==pgn::ui::ticketStagePresentation("audits_assigned").color,"table assignment color equals shared atlas stage color");need(batchedTable->item(0,4)->foreground().color()!=pgn::ui::ticketStagePresentation("assigned").color,"audit assignment is distinct from search-ticket assignment");
 {const auto done=pgn::ui::auditReportPresentation(QJsonObject{{"jobs",QJsonArray{QJsonObject{{"state","committed"}},QJsonObject{{"state","assigned"}}}}});need(done.color==pgn::ui::auditStatusPresentation("committed").color&&done.text=="Audits 1/2 committed","a committed audit is blue, 1/2 (Alex, 10 Dec 2026)");const auto both=pgn::ui::auditReportPresentation(QJsonObject{{"jobs",QJsonArray{QJsonObject{{"state","committed"}},QJsonObject{{"state","committed"}}}}});need(both.text=="Audits 2/2 committed","both audits committed show 2/2");const auto late=pgn::ui::auditReportPresentation(QJsonObject{{"jobs",QJsonArray{QJsonObject{{"state","assigned"},{"expired",true}},QJsonObject{{"state","assigned"},{"expired",true}}}}});need(late.color==pgn::ui::ticketStagePresentation("pending_audits").color,"at E the row returns to orange");}
 for(const auto& entry:pgn::ui::ticketStageLegend()){const auto* key=batched.findChild<QPushButton*>("pgn-work-stage-"+entry.key);need(key&&key->text().endsWith(entry.text)&&key->isChecked()&&key->styleSheet().contains(entry.color.lighter(112).name()),"table legend uses the same palette and stage descriptions");}
 {// Every legend entry switches the rows of its status off and on again (Alex, 16 Dec 2026).
  const auto id=[](int n){return QString::number(n,16).rightJustified(64,'0');};
  const QString root(64,'c'),miner="0014"+QString(40,'a');
  QJsonArray tickets,observed,checks;
  const auto add=[&](int n,bool reported,bool local,const QJsonArray& jobs,bool audited){
   QJsonObject ticket{{"request",id(n)},{"ticket_number",QString::number(n)},{"start",QString::number(n*1000)},{"end",QString::number(n*1000+1000)},{"miner_script",miner}};
   if(reported){
    ticket.insert("report_root",root);
    QJsonObject report{{"request_id",id(n)},{"report_root",root},{"miner_script",miner}};
    if(local){ticket.insert("report_staged",true);ticket.insert("source","gateway_pending");report.insert("source","gateway_pending");report.insert("scientific_accepted",false);}
    else checks.append(QJsonObject{{"request_id",id(n)},{"report_root",root},{"jobs",jobs},{"audited",audited}});
    observed.append(report);
   }
   tickets.append(ticket);
  };
  const auto job=[](int slot,const char* state){return QJsonObject{{"slot",slot},{"attempt",0},{"state",state}};};
  add(1,false,false,{},false);add(2,true,true,{},false);add(3,true,false,{},false);
  add(4,true,false,{job(0,"assigned"),job(1,"assigned")},false);add(5,true,false,{job(0,"committed"),job(1,"assigned")},false);
  add(6,true,false,{job(0,"passed"),job(1,"passed")},true);add(7,true,false,{job(0,"failed"),job(1,"failed")},false);
  QJsonObject all{{"leases",tickets},{"reports",observed},{"audits",checks},{"genesis",QString(64,'a')},{"bestblockhash",QString(64,'b')},{"height",150},{"active_lease_count",7}};
  NetworkWorkView switches([&](int,NetworkWorkView::Result done){done(all,{});},[](const QString&,NetworkWorkView::Result done){done({},"Unavailable");});
  switches.resize(1280,800);switches.show();app.processEvents();
  auto* rows=switches.findChild<QTableWidget*>("pgn-network-ticket-table");auto* keys=switches.findChild<QWidget*>("pgn-network-state-legend");
  const auto key=[&](const QString& stage){return switches.findChild<QPushButton*>("pgn-work-stage-"+stage);};
  auto* find=switches.findChild<QLineEdit*>("pgn-work-ticket-search");
  QPushButton* reload=nullptr;for(auto* button:switches.findChildren<QPushButton*>())if(button->text()=="Refresh")reload=button;
  need(rows&&keys&&find&&reload&&rows->rowCount()==7,"legend fixture shows its seven statuses");
  const auto shown=[&]{QSet<QString> out;for(int row=0;row<rows->rowCount();++row)out.insert(rows->item(row,0)->text());return out;};
  // Alex, 16 Dec 2026: ticket 2, finished with no audit drawn yet, is orange like ticket 3.
  const QStringList stages{"assigned","pending_audits","pending_audits","audits_assigned","audits_committed","audits_passed","audit_failed"};
  const QStringList names{"Searching","Awaiting audits","Awaiting audits","Audits assigned","Audits 1/2 committed","Passed","Audit failed"};
  {// Alex, 26 Dec 2026: the last stage that is on stays on.
   for(const auto& entry:pgn::ui::ticketStageLegend())key(entry.key)->click();
   int on=0;for(auto* button:keys->findChildren<QPushButton*>())on+=button->isChecked();need(on==1&&rows->rowCount()>0,"every stage could be hidden");
   for(auto* button:keys->findChildren<QPushButton*>())if(!button->isChecked())button->click();
   need(rows->rowCount()==7,"the stages do not come back");}
  need(keys->findChildren<QPushButton*>().size()==7&&key("reserved")->text().endsWith("Reserved")&&key("assigned")->text().endsWith("Searching"),"the legend has Reserved and Searching");
  {// Alex, 23 Dec 2026: grey while the ticket is only reserved, turquoise once its range is being computed. A node that
   // does not say it leaves the proof to the tickets themselves: the only open ticket of a miner is the one it computes.
   const auto stageOf=[&](const QJsonValue& started){auto page=all;auto leases=tickets;auto lease=leases[0].toObject();
    lease.remove("started");if(!started.isUndefined())lease.insert("started",started);leases[0]=lease;page.insert("leases",leases);
    NetworkWorkView view([page](int,NetworkWorkView::Result done){done(page,{});},[](const QString&,NetworkWorkView::Result done){done({},"Unavailable");});
    view.resize(1280,800);view.show();app.processEvents();auto* table=view.findChild<QTableWidget*>("pgn-network-ticket-table");
    const auto reservedKey=view.findChild<QPushButton*>("pgn-work-stage-reserved");QString text,colour;
    for(int row=0;row<table->rowCount();++row)if(table->item(row,0)->text()=="Ticket 1"){text=table->item(row,4)->text();colour=table->item(row,4)->foreground().color().name();}
    reservedKey->click();app.processEvents();return text+" "+colour+" "+QString::number(table->rowCount());};
   need(stageOf(false)=="Reserved #9aacb4 6","a ticket not begun is grey, and its own switch hides it");
   need(stageOf(150)=="Searching #2fd6d0 7"&&stageOf(true)=="Searching #2fd6d0 7","a range being computed is turquoise");
   need(stageOf(QJsonValue::Undefined)=="Searching #2fd6d0 7"&&stageOf(QJsonValue::Null)=="Searching #2fd6d0 7","the only open ticket of a miner is taken as being computed");
   const auto open=[](const char* request,const char* miner,int issued,int worker=-1){QJsonObject lease{{"request",request},{"state","assigned"},{"miner_script",miner},{"issued_time",issued}};if(worker>=0)lease.insert("worker",worker);return lease;};
   const auto proven=[](const QJsonArray& leases){QStringList found;for(const auto& ticket:pgn::ui::computingTickets(leases))found<<ticket.section('|',0,0);found.sort();return found.join(' ');};
   need(proven({open("b","m",200),open("a","m",100),open("c","n",150)})=="a c","the next ticket waits, whatever the order of the rows; another miner is apart");
   need(proven({open("b","m",200,0),open("a","m",100,32),open("d","m",210,1),open("c","m",190,33)})=="a c","each card named by the node computes its oldest ticket");
   need(proven({open("a","m",100),open("b","m",100)}).isEmpty()&&proven({open("a","m",0),open("b","m",100)}).isEmpty(),"two tickets without an order prove nothing");
   need(proven({open("a","m",0),open("b","m",100),open("c","m",50)}).isEmpty()&&proven({open("c","m",50),open("b","m",100),open("a","m",0)}).isEmpty(),"an unknown hour proves nothing, wherever its row is");
   need(proven({open("a","m",100),open("b","m",100),open("c","m",50)})=="c"&&proven({open("c","m",50),open("b","m",100),open("a","m",100)})=="c","two equal hours do not hide an older ticket");
   need(pgn::ui::computingTickets({open("a","m",100),open("b","n",50),open("a","n",100)})==QSet<QString>{"a|m","b|n"},"the same range held by two miners is two tickets");
   auto reported=open("a","m",100);reported.insert("report_root",root);
   need(proven({reported,open("b","m",200)})=="b","once the first ticket is handed in, the next one is being computed");
   // The view itself, with real rows: the colour, the word and the tooltip of each ticket.
   const QString other="0014"+QString(40,'b');
   const auto held=[&](int n,const QString& owner,int issued){return QJsonObject{{"request",id(n)},{"ticket_number",QString::number(n)},{"start",QString::number(n*1000)},{"end",QString::number(n*1000+1000)},{"miner_script",owner},{"state","assigned"},{"source","gateway_pending"},{"issued_time",issued}};};
   const auto pageOf=[&](const QJsonArray& leases,int total){QJsonObject page{{"leases",leases},{"reports",QJsonArray{}},{"audits",QJsonArray{}},{"genesis",QString(64,'a')},{"bestblockhash",QString(64,'b')},{"height",150}};if(total>=0)page.insert("active_lease_count",total);return page;};
   const auto cell=[](NetworkWorkView& view,int n){auto* table=view.findChild<QTableWidget*>("pgn-network-ticket-table");for(int row=0;row<table->rowCount();++row)if(table->item(row,0)->text()==QString("Ticket %1").arg(n))return table->item(row,4);return static_cast<QTableWidgetItem*>(nullptr);};
   const auto unread=[](const QString&,NetworkWorkView::Result done){done({},"Unavailable");};
   {const auto two=pageOf({held(11,miner,1700000200),held(12,miner,1700000100),held(13,other,1700000150)},3);
    NetworkWorkView view([two](int,NetworkWorkView::Result done){done(two,{});},unread);view.resize(1280,800);view.show();app.processEvents();
    need(cell(view,12)->text()=="Searching"&&cell(view,13)->text()=="Searching"&&cell(view,11)->text()=="Reserved","of two tickets of a miner, the oldest is turquoise and the next one grey");
    need(cell(view,11)->toolTip().contains("older ticket"),"the grey one says why");
    need(cell(view,12)->toolTip()=="Its miner's oldest open ticket: most likely being computed."&&cell(view,13)->toolTip()==cell(view,12)->toolTip(),"a turquoise that is deduced says so");}
   {auto begun=held(12,miner,1700000100);begun.insert("started",1700000130);const auto one=pageOf({begun},1);
    NetworkWorkView view([one](int,NetworkWorkView::Result done){done(one,{});},unread);view.resize(1280,800);view.show();app.processEvents();
    need(cell(view,12)->toolTip().startsWith("The range of this ticket is being computed."),"a start told by its miner is stated");}
   {QString running;const QString address="tpgn1qpppppppppppppppppppppppppppppppp7vnf67",mine=pgn::social::segwitV0Script(address);const auto two=pageOf({held(11,mine,1700000200),held(12,mine,1700000100),held(11,other,1700000300),held(14,other,1700000050)},4);
    NetworkWorkView view([two](int,NetworkWorkView::Result done){done(two,{});},unread);view.setMiningIdentity(QString(64,'a'),address);
    view.runningHere=[&]{return running;};view.resize(1280,800);view.show();app.processEvents();
    running=id(11);QElapsedTimer waited;waited.start();while(waited.elapsed()<1500)app.processEvents(QEventLoop::AllEvents,20);
    int turquoise=0,stated=0;auto* table=view.findChild<QTableWidget*>("pgn-network-ticket-table");for(int row=0;row<table->rowCount();++row){const bool here=table->item(row,0)->text()=="Ticket 11"&&table->item(row,4)->text()=="Searching";
     turquoise+=here;stated+=here&&table->item(row,4)->toolTip().startsWith("The range of this ticket is being computed.");}
    need(stated==1&&cell(view,14)->toolTip().contains("most likely"),"what this computer says of its own ticket is stated; another miner's ticket stays a deduction");
    need(turquoise==1,"what this computer computes is turquoise on its own row, not on another miner's row of the same range");}
   {// 260 open tickets of 130 miners: the first page has no finished ticket, and nothing on it shows that an older one is missing.
    QJsonArray work;for(int n=0;n<260;++n)work.append(held(1000+n,"0014"+QString::number(n%130).rightJustified(40,'0'),1700001000-n));
    auto finished=held(2000,miner,1700000000);finished.insert("report_root",root);work.append(finished);
    bool answer=false;int reads=0;
    NetworkWorkView view([&](int offset,NetworkWorkView::Result done){if(offset&&!answer){done({},"late");return;}++reads;QJsonArray rows;for(int n=offset;n<std::min<int>(offset+100,int(work.size()));++n)rows.append(work[n]);done(pageOf(rows,int(work.size())),{});},unread);
    view.resize(1280,800);view.show();app.processEvents();
    need(cell(view,1000)->text()=="Reserved"&&cell(view,1000)->toolTip().contains("not known here"),"a part of the list tells nothing of a miner, and says so");
    answer=true;NetworkWorkView large([&](int offset,NetworkWorkView::Result done){++reads;QJsonArray rows;for(int n=offset;n<std::min<int>(offset+100,int(work.size()));++n)rows.append(work[n]);done(pageOf(rows,int(work.size())),{});},unread);
    large.resize(1280,800);reads=0;large.show();app.processEvents();
    need(reads==3,"the pages of the open tickets are read once, up to the first finished one");
    need(cell(large,1000)->text()=="Reserved"&&cell(large,1000)->toolTip().contains("older ticket"),"the next ticket of a miner stays grey on a large network");
    static_cast<pgn::ui::TablePager*>(large.findChild<QWidget*>("pgn-work-pager"))->onPage(1);app.processEvents();
    need(cell(large,1199)&&cell(large,1199)->text()=="Searching","and the oldest one is turquoise on its page");}
   {const auto one=pageOf({held(11,miner,1700000200)},-1);NetworkWorkView view([one](int,NetworkWorkView::Result done){done(one,{});},unread);view.resize(1280,800);view.show();app.processEvents();
    need(!cell(view,11)||cell(view,11)->text()=="Reserved","a node that does not count its tickets proves nothing");}
  }
  for(int n=0;n<7;++n){
   bool found=false;for(int row=0;row<7;++row)found|=rows->item(row,0)->text()==QString("Ticket %1").arg(n+1)&&rows->item(row,4)->text()==names[n];
   need(found,qPrintable("fixture row shows its own status: "+names[n]));
   need(key(stages[n]),"each status has its legend entry");
   const int same=int(stages.count(stages[n]));
   key(stages[n])->click();app.processEvents();
   need(rows->rowCount()==7-same&&!shown().contains(QString("Ticket %1").arg(n+1)),"one click hides only the rows of that status");
   int off=0;for(const auto* b:keys->findChildren<QPushButton*>())off+=!b->isChecked();need(off==1&&!key(stages[n])->isChecked(),"the legend entry is greyed");
   reload->click();app.processEvents();need(rows->rowCount()==7-same,"a refresh keeps the choice");
   key(stages[n])->click();app.processEvents();
   need(rows->rowCount()==7&&key(stages[n])->isChecked(),"a second click brings the rows back");
  }
  {// Each audit dot has the colour the legend gives to its state.
   const QHash<QString,QStringList> dots{{"Ticket 2",{"awaiting","awaiting"}},{"Ticket 3",{"awaiting","awaiting"}},{"Ticket 4",{"assigned","assigned"}},{"Ticket 5",{"committed","assigned"}},{"Ticket 6",{"passed","passed"}},{"Ticket 7",{"failed","failed"}}};
   for(int row=0;row<rows->rowCount();++row){
    const auto wanted=dots.value(rows->item(row,0)->text());
    for(int slot=0;slot<2;++slot){const auto* dot=rows->item(row,2+slot);
     if(wanted.isEmpty())need(dot->data(Qt::UserRole+2)=="unavailable"&&dot->data(Qt::UserRole+3).value<QColor>()==pgn::ui::ticketStagePresentation("reserved").color,"no audit yet: a grey dash");
     else need(dot->data(Qt::UserRole+2)==wanted[slot]&&dot->data(Qt::UserRole+3).value<QColor>()==pgn::ui::auditStatusPresentation(wanted[slot]).color,"an audit dot has the colour of its state");
    }
   }
   const QHash<QString,QString> follows{{"pending_audits","awaiting"},{"audits_assigned","assigned"},{"audits_passed","passed"},{"audit_failed","failed"}};
   for(auto entry=follows.begin();entry!=follows.end();++entry)for(int slot=0;slot<2;++slot)
    need(pgn::ui::auditSlotIndicator({},slot,true,entry.key()).color==pgn::ui::ticketStagePresentation(entry.key()).color&&pgn::ui::auditSlotIndicator({},slot,true,entry.key()).state==entry.value(),"without details, a dot follows the ticket's status");
  }
  {// Hiding the status of the selected ticket empties its details; hiding another one keeps them.
   auto* evidence=switches.findChild<QTreeWidget*>("pgn-network-ticket-evidence");need(evidence,"evidence panel present");
   int row=-1;for(int r=0;r<rows->rowCount();++r)if(rows->item(r,0)->text()=="Ticket 4")row=r;
   rows->selectRow(row);app.processEvents();need(rows->selectedItems().size()>0,"ticket 4 selected");
   const auto subject=[&]{return evidence->property("pgn_evidence_id").toString();};
   const auto before=evidence->topLevelItemCount();
   key("assigned")->click();app.processEvents();need(rows->selectedItems().size()>0&&evidence->topLevelItemCount()==before,"another status hidden: the selection stays");
   key("audits_assigned")->click();app.processEvents();need(rows->selectedItems().isEmpty()&&subject().isEmpty()&&!evidence->topLevelItemCount(),"the details of a hidden ticket are gone");
   key("assigned")->click();key("audits_assigned")->click();app.processEvents();need(rows->rowCount()==7,"all rows back");
  }
  for(const auto& stage:QSet<QString>(stages.begin(),stages.end()))key(stage)->click();  // one click per legend entry
  app.processEvents();need(!rows->rowCount(),"every status can be hidden");
  find->setText("3");app.processEvents();need(shown()==QSet<QString>{"Ticket 3"},"a ticket asked for by its number always shows");
  find->clear();app.processEvents();need(!rows->rowCount(),"the choice returns after the search");
  for(const auto& stage:QSet<QString>(stages.begin(),stages.end()))key(stage)->click();  // one click per legend entry
  auto& unknown=all;auto bare=unknown.value("audits").toArray();while(!bare.isEmpty())bare.removeFirst();
  unknown.insert("audits",bare);reload->click();app.processEvents();
  for(const auto& stage:QSet<QString>(stages.begin(),stages.end()))key(stage)->click();  // one click per legend entry
  app.processEvents();need(rows->rowCount()==5&&rows->item(0,4)->text()=="Status unavailable","an unknown status is never hidden");
  for(const auto& stage:QSet<QString>(stages.begin(),stages.end()))key(stage)->click();  // one click per legend entry
  all.insert("audits",checks);reload->click();app.processEvents();
  // A real click on the first entry, through the label itself.
  auto* searching=key("assigned");const QPoint first=searching->rect().center();
  for(const auto type:{QEvent::MouseMove,QEvent::MouseButtonPress,QEvent::MouseButtonRelease}){
   QMouseEvent click(type,first,searching->mapToGlobal(first),type==QEvent::MouseMove?Qt::NoButton:Qt::LeftButton,type==QEvent::MouseButtonPress?Qt::LeftButton:Qt::NoButton,Qt::NoModifier);
   QApplication::sendEvent(searching,&click);
  }
  app.processEvents();need(rows->rowCount()==6&&!shown().contains("Ticket 1"),"a real mouse click on Searching hides it");
  if(argc>1)switches.grab().save(QDir(QString::fromLocal8Bit(argv[1])).filePath("legende-searching-masque.png"));
  for(int width:{700,1000,1280}){switches.resize(width,800);app.processEvents();
   for(const auto* b:keys->findChildren<QPushButton*>())need(keys->rect().contains(b->geometry())&&b->width()>=b->sizeHint().width(),"the legend is never cut");}
 }
 NetworkWorkView partial([&](int,NetworkWorkView::Result consume){consume(thin,{});},[&](const QString& id,NetworkWorkView::Result consume){++thinReads;auto value=page;QJsonArray one;for(const auto& row:leases)if(row.toObject().value("request").toString()==id)one.append(row);value.insert("leases",one);for(const auto* key:{"reports","audits"}){QJsonArray found;for(const auto& row:page.value(key).toArray())if(row.toObject().value("request_id").toString()==id)found.append(row);value.insert(key,found);}consume(value,{});});
 partial.resize(1280,800);partial.show();for(int n=0;n<30;++n)app.processEvents();need(thinReads>=2&&thinReads<=9,"partial page uses bounded visible prefetch, not100detailRPC");
 auto* partialTable=partial.findChild<QTableWidget*>("pgn-network-ticket-table");const int prefetched=thinReads;partialTable->setCurrentCell(1,0);partialTable->selectRow(1);app.processEvents();need(thinReads==prefetched,"prefetched visible selection is immediate without another RPC");const auto exact=partial.property("pgn_selected_ticket_evidence").toJsonObject();need(exact.value("reports").toArray().size()==1&&exact.value("audits").toArray().size()==1,"omitted page report/audit is fetched, never labeled absent");need(partial.property("pgn_ticket_detail_cache_size").toInt()<=64,"detail cache remains bounded");
 const QString first="39614081257132168796771975127",last="39614081257132168796771975167";
 auto preciseLease=leases[0].toObject();preciseLease.insert("start",first);preciseLease.insert("end",last);
 auto preciseAudit=audits[0].toObject();auto preciseJobs=preciseAudit["jobs"].toArray();auto preciseJob=preciseJobs[0].toObject();preciseJob.insert("ranges",QJsonArray{QJsonObject{{"index",0},{"start",first},{"end",last}}});preciseJobs[0]=preciseJob;preciseAudit.insert("jobs",preciseJobs);
 auto precisePage=page;precisePage.insert("leases",QJsonArray{preciseLease});precisePage.insert("reports",QJsonArray{reports[0]});precisePage.insert("audits",QJsonArray{preciseAudit});
 NetworkWorkView precise([&](int,NetworkWorkView::Result consume){consume(precisePage,{});},[&](const QString&,NetworkWorkView::Result){need(false,"coherent precise page needs no detail RPC");});precise.resize(1280,800);precise.show();app.processEvents();precise.findChild<QTableWidget*>("pgn-network-ticket-table")->selectRow(0);app.processEvents();
 auto* preciseTree=precise.findChild<QTreeWidget*>();QString startText,endText;QTreeWidgetItem* partition=nullptr;
 for(QTreeWidgetItemIterator item(preciseTree);*item;++item){if((*item)->text(0)=="Start · scientific / binary")startText=(*item)->text(1);if((*item)->text(0)=="End · scientific / binary")endText=(*item)->text(1);if((*item)->text(0)=="Partition 0")partition=*item;}
 const auto coordinates=pgn::ui::positionRangeFormats(first,last);
 for(auto* text:{&startText,&endText})text->replace(QChar(0x00a0),QChar(' '));  // "≈" and "×" never stand alone at the end of a line
 need(startText.contains(coordinates.start.decimal)&&endText.contains(coordinates.end.decimal)&&startText!=endText,"close95bit scientific bounds remain visibly distinct");
 need(partition&&partition->text(1)==pgn::ui::positionFormats("40").inlineText()+" positions","audit partition uses common three-notation quantity");need(partition->childCount()==3&&partition->child(0)->text(1)=="["+first+", "+last+")","audit exact bounds remain selectable below compact quantity");
 // Audit slots remain compact and selected evidence retains the exact quantity.
 const auto selectedBefore=view.property("pgn_selected_ticket_evidence");
 // The tab reads its page again by itself every five seconds: on a busy computer that reading fell inside the resizes below
 // and was counted as theirs (24 Dec 2026). It waits here, so only a reading asked by a resize is counted.
 view.setRefreshInterval(600000);
 auto* detailBefore=tree->topLevelItem(0);const int readsBefore=pageReads,detailsBefore=detailReads;
 need(table->columnCount()==12&&table->horizontalHeader()->visualIndex(7)==2&&table->horizontalHeader()->visualIndex(8)==3&&table->horizontalHeader()->visualIndex(11)==6&&table->horizontalHeaderItem(1)->text()=="Range start"&&table->horizontalHeaderItem(7)->text()=="Rosettes"&&table->horizontalHeaderItem(2)->text()=="Audit 1"&&table->horizontalHeaderItem(3)->text()=="Audit 2","distinct adjacent audit columns");
 for(int width:{640,900,1400,1920,640,1920}){
  view.resize(width,800);for(int n=0;n<6;++n)app.processEvents();
  need(table->rowHeight(99)==std::max(24,table->fontMetrics().lineSpacing()+8),"audit indicators retain compact rows");
  for(int col:{0,1,2,3,4,5,6,7})need(table->isColumnHidden(col)||table->columnWidth(col)>=table->sizeHintForIndex(table->model()->index(99,col)).width(),"themed delegate fits complete cell"); // column 7 hidden since the merit sits by the rosette
  need(table->currentRow()==99&&table->selectionModel()->isRowSelected(99,QModelIndex()),"resize retains row selection");
  need(tree->topLevelItem(0)==detailBefore&&view.property("pgn_selected_ticket_evidence")==selectedBefore,"resize preserves exact evidence without rebuilding");
 }
 need(pageReads==readsBefore&&detailReads==detailsBefore,"resizing adds no network reads");
 const auto indicator=pgn::ui::auditSlotIndicator(QJsonObject{{"jobs",QJsonArray{QJsonObject{{"slot",0},{"state","passed"}},QJsonObject{{"slot",1},{"state","committed"}}}}},0,true);
 need(indicator.state=="passed","only an explicitly passed slot gets a success indicator");
 need(pgn::ui::auditSlotIndicator(QJsonObject{{"audited",true}},0,true).state=="unavailable","aggregate success without slot data never fabricates a check");
 need(pgn::ui::auditSlotIndicator(QJsonObject{{"jobs",QJsonArray{QJsonObject{{"slot",0},{"state","passed"}},QJsonObject{{"slot",0},{"state","passed"}}}}},0,true).state=="unavailable","duplicate slots do not fabricate success");
 need(table->item(99,2)->data(Qt::UserRole+2).toString()=="passed"&&!table->item(99,2)->icon().isNull(),"real widget exposes confirmed passed slot with native icon");
 need(table->item(99,3)->data(Qt::UserRole+2).toString()=="unavailable","missing second slot on a validated aggregate remains unavailable");
 need(table->item(99,2)->data(Qt::AccessibleTextRole).toString()=="Audit 1: Passed","icon retains accessible meaning");
 auto broadLease=preciseLease;broadLease.insert("start","0");auto broadPage=precisePage;broadPage.insert("leases",QJsonArray{broadLease});
 NetworkWorkView broad([&](int,NetworkWorkView::Result consume){consume(broadPage,{});},[&](const QString&,NetworkWorkView::Result){need(false,"wide95bit page needs no detail read");});broad.resize(640,800);broad.show();for(int n=0;n<6;++n)app.processEvents();broad.findChild<QTableWidget*>("pgn-network-ticket-table")->selectRow(0);app.processEvents();
 auto* broadTable=broad.findChild<QTableWidget*>("pgn-network-ticket-table");const auto broadCount=pgn::ui::positionFormats(last);QString broadText;
 for(QTreeWidgetItemIterator item(broad.findChild<QTreeWidget*>());*item;++item)if((*item)->text(0)=="Positions")broadText=(*item)->text(1);
 broadText.replace(QChar(0x00a0),QChar(0x20));  // "×" never stands alone at the end of a line
 {
  // Rosettes and their badges stay inside their row: the row above, drawn again under the pointer, wiped what stood on it (Alex, 23 Dec 2026).
  auto* column=broad.findChild<QTableWidget*>("pgn-network-ticket-table");auto* painterOf=column->itemDelegateForColumn(7);
  QTableWidgetItem sample;sample.setData(pgn::ui::gapRosetteCountsRole,QVariantList{2,12,3,5});sample.setData(pgn::ui::gapRosetteWaitingRole,QVariantList{0,1,0,0});
  const int row=column->rowCount();column->setRowCount(row+1);column->setItem(row,7,new QTableWidgetItem(sample));
  const int height=column->verticalHeader()->defaultSectionSize();QImage sheet(220,3*height,QImage::Format_ARGB32_Premultiplied);sheet.fill(Qt::transparent);
  {QPainter paint(&sheet);QStyleOptionViewItem option;option.widget=column;option.font=column->font();option.rect=QRect(0,height,220,height);option.decorationSize=column->iconSize();
   painterOf->paint(&paint,option,column->model()->index(row,7));}
  bool inside=true,drawn=false;for(int y=0;y<sheet.height();++y)for(int x=0;x<sheet.width();++x)if(qAlpha(sheet.pixel(x,y))){if(y<height||y>=2*height)inside=false;else drawn=true;}
  need(drawn&&inside,"rosettes and badges stay inside their row");column->setRowCount(row);
 }
 {
  // A node that has not answered yet: the last tickets known stand in the table, and its answer replaces them (Alex, 23 Dec 2026).
  NetworkWorkView::Result answer;int asked=0;
  NetworkWorkView slow([&](int,NetworkWorkView::Result consume){++asked;answer=std::move(consume);},[](const QString&,NetworkWorkView::Result){});slow.resize(900,600);slow.show();for(int n=0;n<6;++n)app.processEvents();
  auto* rows=slow.findChild<QTableWidget*>("pgn-network-ticket-table");need(asked>0&&rows->rowCount()==0,"the node is asked and has not answered");
  auto kept=broadPage;for(const auto* key:{"bestblockhash","height","active_lease_count","ticket_count_minimum"})kept.remove(QLatin1String(key));
  slow.showKept(kept);need(rows->rowCount()==broadTable->rowCount()&&rows->item(0,0)->text()==broadTable->item(0,0)->text(),"the last tickets known show without the node");
  auto next=broadPage;next.insert("leases",QJsonArray{});next.insert("reports",QJsonArray{});next.insert("audits",QJsonArray{});next.insert("active_lease_count",0);
  need(bool(answer),"the node is still being asked");answer(next,{});app.processEvents();need(rows->rowCount()==0,"the answer of the node replaces them");
  slow.showKept(kept);need(rows->rowCount()==0,"never shown again after an answer");
 }
 need(broadText==broadCount.inlineText().replace(QChar(0x00a0),QChar(0x20)),"exact95bit quantity remains in evidence");
 need(broadTable->item(0,1)->text()=="0"&&broadTable->item(0,1)->toolTip().contains("[0, "+last+")"),"the range start is shown and the exact95bit interval stays in the tooltip");
 // Robert (13 Dec 2026): range starts in scientific notation, and the best Gold merit of each range.
 need(pgn::ui::ticketRangeStartText("150184500000000000000")=="1.501845e20"&&pgn::ui::ticketRangeStartText("100000000000000000000")=="1e20"&&pgn::ui::ticketRangeStartText("123456789012345")=="~1.23456789e14"&&pgn::ui::ticketRangeStartText("12345")=="12345","range starts in scientific notation");
 {const auto number=broadLease.value("ticket_number").toString();need(!number.isEmpty(),"broad lease has a ticket number");
  need(broadTable->item(0,7)&&broadTable->item(0,7)->text().isEmpty(),"a range without a Gold keeps an empty merit cell");
  const auto paid=std::make_shared<pgn::ui::NetworkWorkView::TicketRewards>();paid->goldMerit=28.0254;const auto asked=std::make_shared<QStringList>();broad.readTicketRewards=[=](const QString& n){*asked<<n;return n==number?*paid:pgn::ui::NetworkWorkView::TicketRewards{};};broad.rewardsRead();need(*asked==QStringList{number},"only the tickets shown are asked, once each");app.processEvents();need(broadTable->item(0,7)->data(pgn::ui::gapRosetteMeritRole).toString()=="28.025","the Gold merit of the range is shown");need(!broadTable->isColumnHidden(7)&&broadTable->horizontalHeader()->visualIndex(7)==2&&broadTable->horizontalHeader()->visualIndex(1)==1&&!broadTable->item(0,0)->data(pgn::ui::gapRosetteMeritRole).isValid(),"Robert 20 Dec 22:02: Ticket, then Range start, then the merit and rosettes");
  paid->counts={1,2,0,5};broad.rewardsRead();app.processEvents();need(broadTable->item(0,8)->text()=="1"&&broadTable->item(0,9)->text()=="2"&&broadTable->item(0,10)->text().isEmpty()&&broadTable->item(0,11)->text()=="5","Robert's Gold, Silver, Bronze and Rust counts per ticket");
  need(broadTable->item(0,7)->data(pgn::ui::gapRosetteCountsRole).toList()==QVariantList{1,2,0,5}&&!broadTable->item(0,0)->data(pgn::ui::gapRosetteCountsRole).isValid()&&broadTable->isColumnHidden(8)&&broadTable->isColumnHidden(11)&&dynamic_cast<pgn::ui::GapRosetteDelegate*>(broadTable->itemDelegateForColumn(7)),"the four rosettes are drawn in their own cell, one fixed place per colour");
  need(broadTable->columnWidth(1)<=std::max(broadTable->fontMetrics().horizontalAdvance(broadTable->item(0,1)->text()),QFontMetrics(QFont("Segoe UI",-1,600)).horizontalAdvance("Range start")+12)+40,"Range start keeps the width of its text (Robert 20 Dec 22:02)");
  {int asked=0;bool answered=false;broad.readWaitingRosettes=[&asked,&answered,number](const QJsonArray& leases,std::function<void(QHash<QString,QList<int>>)> done){++asked;for(const auto& v:leases)answered=answered||v.toObject().value("ticket_number")==number;done({{number,{0,1,3,0}}});};
   broad.rewardsRead();app.processEvents();const auto* cell=broadTable->item(0,7);need(asked==1&&answered,"the waiting rosettes of the rows shown are asked once per block");
   need(cell->data(pgn::ui::gapRosetteWaitingRole).toList()==QVariantList{0,1,3,0}&&cell->data(pgn::ui::gapRosetteCountsRole).toList()==QVariantList{1,2,0,5}&&cell->toolTip().contains("waiting for payment: 1 Silver, 3 Bronze"),"the rosettes found and not paid yet stand on their row, apart from the paid ones");
   need(broadTable->item(0,9)->text()=="2","a waiting rosette is never counted as paid");
   // Rosettes come after their report, while the page stays the same: the next read of the page asks for them again.
   QElapsedTimer late;late.start();while(late.elapsed()<15100)app.processEvents(QEventLoop::AllEvents,50);const int before=asked;broad.hide();broad.show();for(int n=0;n<6;++n)app.processEvents();need(asked==before+1,"an unchanged page asks again for the rosettes found meanwhile");}
  {QPixmap shot(broadTable->viewport()->size());broadTable->viewport()->render(&shot);need(!shot.isNull(),"the Ticket cell with its rosettes paints");}broad.readWaitingRosettes=nullptr;}
 // The blocks a Gold found come from the coinbases (Rewards), never from the report's settling "block"/"height".
 {QJsonArray goldReports;goldReports.append(QJsonObject{{"request_id","r290"},{"gold",true},{"height",120}});goldReports.append(QJsonObject{{"request_id","r301"},{"gold",false}});
  goldReports.append(QJsonObject{{"request_id","r9"},{"gold",true},{"gold_blocks",QJsonArray{9}}});QJsonObject goldPage;goldPage.insert("reports",goldReports);
  const auto annotated=pgn::ui::workPageWithGoldBlocks(goldPage,{{"r290",{112,173,176}},{"r9",{10}}});const auto rows=annotated.value("reports").toArray();
  need(rows[0].toObject().value("gold_blocks").toArray()==QJsonArray{112,173,176}&&rows[0].toObject().value("height").toInt()==120,"a Gold report gets the blocks it found and keeps its settling height");
  need(!rows[1].toObject().contains("gold_blocks")&&rows[2].toObject().value("gold_blocks").toArray()==QJsonArray{9},"other reports and blocks the page already gives are left alone");
  need(pgn::ui::workPageWithGoldBlocks(goldPage,{})==goldPage,"without Rewards the page is unchanged");
  broad.readGoldBlocks=[](const QString&){return QList<qint64>{112};};broad.rewardsRead();app.processEvents();need(broadTable->rowCount()==1,"Gold blocks redraw the same rows");
  {// Read beside the interface: what is shown stays until the new values, one reading at a time, then one drawing.
   using Batch=pgn::ui::NetworkWorkView::RewardsBatch;QList<std::function<void(Batch)>> waiting;QStringList numbers;const auto number=broadLease.value("ticket_number").toString();
   broad.readRewardsBatch=[&](const QStringList& asked,const QStringList&,std::function<void(Batch)> done){numbers=asked;waiting.append(std::move(done));};
   const auto before=broadTable->item(0,8)->text();broad.rewardsRead();broad.rewardsRead();app.processEvents();
   need(waiting.size()==1&&numbers.contains(number)&&broadTable->item(0,8)->text()==before,"a new block keeps the rosettes shown while they are read, one reading at a time");
   Batch batch;pgn::ui::NetworkWorkView::TicketRewards more;more.counts={3,0,0,0};more.goldMerit=29.5;batch.rewards.insert(number,more);
   waiting.takeFirst()(batch);app.processEvents();
   need(waiting.size()==1&&broadTable->item(0,8)->text()=="3","the values just read are shown, and a block that came meanwhile is read once more");
   Batch failed;failed.read=false;waiting.takeFirst()(failed);app.processEvents();
   need(waiting.isEmpty()&&broadTable->item(0,8)->text()=="3","a reading that failed empties nothing");
   broad.readRewardsBatch={};broad.rewardsRead();app.processEvents();}}
 auto* mockAnimation=new QWidget;mockAnimation->setMinimumHeight(220);view.setAuditAnimation(mockAnimation);view.resize(1280,900);app.processEvents();auto* split=view.findChild<QSplitter*>("pgn-network-map-split");split->setSizes({450,200});app.processEvents();const int changedHeight=mockAnimation->height();const auto chosen=view.property("pgn_selected_ticket_evidence");const int beforeResetReads=pageReads;view.atlasCommand(QJsonObject{{"action","reset_layout"}});app.processEvents();need(changedHeight!=mockAnimation->height()&&mockAnimation->height()==290,"Reset view restores exact default animation height");need(view.property("pgn_selected_ticket_evidence")==chosen&&pageReads==beforeResetReads,"Reset view preserves selected evidence and does no RPC");

 {
 QJsonArray ordered;for(int i=300;i>0;--i){auto row=leases.first().toObject();row.insert("request",QString::number(i,16).rightJustified(64,'0'));row.insert("ticket_number",QString::number(i));row.insert("issued",i);ordered.append(row);}
 int seekReads=0,remoteDetails=0;
 const auto one=[&](const QString& id){for(const auto& v:ordered)if(v.toObject().value("request")==id)return v.toObject();return QJsonObject{};};
 NetworkWorkView paged([&](int offset,NetworkWorkView::Result done){++seekReads;QJsonArray part;for(int i=offset;i<std::min(offset+100,int(ordered.size()));++i)part.append(ordered[i]);auto result=page;result.insert("leases",part);result.insert("reports",QJsonArray{});result.insert("audits",QJsonArray{});result.insert("active_lease_count",300);done(result,{});},[&](const QString& id,NetworkWorkView::Result done){++remoteDetails;auto result=page;result.insert("leases",QJsonArray{one(id)});result.insert("reports",QJsonArray{});result.insert("audits",QJsonArray{});done(result,{});},nullptr,[](const QString&,const QString&,int,auto done){done({},"Separate atlas transport is outside this page-selection fixture");});
 paged.resize(1366,990);paged.show();app.processEvents();
 auto* selectedTable=paged.findChild<QTableWidget*>("pgn-network-ticket-table");auto* pointCallback=static_cast<pgn::ui::TicketAtlasView*>(paged.findChild<QWidget*>("pgn-ticket-atlas"));need(selectedTable&&pointCallback,"actual table and atlas selection callback available");
 const auto selectPoint=[&](int n){const auto id=QString::number(n,16).rightJustified(64,'0');pointCallback->inspect(id,QString::number(n));app.processEvents();QTableWidgetItem* item=nullptr;for(int row=0;row<selectedTable->rowCount();++row)if(selectedTable->item(row,0)->data(Qt::UserRole).toString()==id)item=selectedTable->item(row,0);need(item!=nullptr,"atlas-selected ticket appears on current table page");need(item->isSelected(),"atlas-selected row is highlighted");need(selectedTable->viewport()->rect().intersects(selectedTable->visualItemRect(item)),"selected row is scrolled into the visible viewport");need(paged.property("pgn_selected_ticket_evidence").toJsonObject().value("leases").toArray().first().toObject().value("request")==id,"right evidence and selected row identify the same ticket");};
 selectPoint(250);selectPoint(50);need(seekReads<=6,"page lookup is bounded, not a whole-history walk");paged.close();
 }
 

 { // A late response may have the same selected id but belong to an earlier click.
 QJsonObject lease=leases.first().toObject();
 const auto a=lease.value("request").toString(),b=QString(64,'7');
 QJsonObject thin=page;thin.insert("leases",QJsonArray{lease});thin.insert("reports",QJsonArray{});thin.insert("audits",QJsonArray{});
 thin.insert("height",171);thin.insert("bestblockhash",QString(64,'9'));thin.insert("active_lease_count",1);
 QList<NetworkWorkView::Result> aCalls;
 NetworkWorkView raced([&](int,NetworkWorkView::Result done){done(thin,{});},
     [&](const QString& id,NetworkWorkView::Result done){if(id==a)aCalls.append(std::move(done));},
     nullptr,[](const QString&,const QString&,int,auto done){done({},"Separate atlas data is outside the ordering fixture");});
 raced.resize(1366,850);raced.show();app.processEvents();
 auto* point=static_cast<pgn::ui::TicketAtlasView*>(raced.findChild<QWidget*>("pgn-ticket-atlas"));
 need(point&&aCalls.size()==1,"first point evidence request remains outstanding");
 raced.resize(930,850);app.processEvents();need(aCalls.size()==1,"resize adds zero point evidence reads");
 point->inspect(b,{});point->inspect(a,{});app.processEvents();
 need(aCalls.size()==2,"same ticket was selected again after another ticket");
 auto* racedTable=raced.findChild<QTableWidget*>("pgn-network-ticket-table");
 need(racedTable->currentRow()==0&&racedTable->item(0,0)->isSelected(),"current point is visible on the narrower table");
 // Both requests share the page tip. The selection generation alone must
 // reject the delayed answer. A different tip is covered separately in D42.
 auto fresh=thin;
 fresh.insert("reports",QJsonArray{QJsonObject{{"request_id",a},{"block",QString(64,'c')},{"height",171}}});
 aCalls[1](fresh,{});
 auto fromOlderClick=thin;
 fromOlderClick.insert("reports",QJsonArray{QJsonObject{{"request_id",a},{"block",QString(64,'d')},{"height",170}}});
 aCalls[0](fromOlderClick,{});
 const auto evidence=raced.property("pgn_selected_ticket_evidence").toJsonObject();
 const auto keptReports=evidence.value("reports").toArray();
 const bool keptNewest=evidence.value("height")==171&&keptReports.size()==1
     &&keptReports.first().toObject().value("block").toString()==QString(64,'c');
 QPushButton* open=nullptr;QPushButton* reread=nullptr;
 for(auto* button:raced.findChildren<QPushButton*>()){
     if(button->text()=="Open block")open=button;
     if(button->text()=="Refresh")reread=button;
 }
 need(open&&reread&&open->isEnabled(),"confirmed block is available on the current evidence");
 lease.remove("report_root");thin.insert("leases",QJsonArray{lease});
 thin.insert("height",172);thin.insert("bestblockhash",QString(64,'a'));
 raced.resize(1366,850);reread->click();app.processEvents();
 const bool clearedBlock=!open->isEnabled();
 std::cout<<"Delayed repeated-selection kept newest: "<<keptNewest<<"; report removal disabled Open block: "<<clearedBlock<<"\n";
 need(keptNewest,"delayed response from before selecting the other point replaced current evidence");
 need(clearedBlock,"report removed on the same point but Open block still uses a previous branch");
 need(racedTable->currentRow()==0&&racedTable->item(0,0)->isSelected(),"same selected row remains visible after reorganization");
 raced.close();
 }

 { // Exhaustive native-atlas projection: all 36 logical slot pairs.
 const QString states[]{"awaiting","assigned","expired","committed","passed","failed"};
 const char* expected[6][6]{
  {"pending_audits","audits_assigned","pending_audits","audits_assigned","audits_assigned","audit_failed"},
  {"audits_assigned","audits_assigned","audits_assigned","audits_assigned","audits_assigned","audit_failed"},
  {"pending_audits","audits_assigned","pending_audits","audits_assigned","audits_assigned","audit_failed"},
  {"audits_assigned","audits_assigned","audits_assigned","audits_assigned","audits_assigned","audit_failed"},
  {"audits_assigned","audits_assigned","audits_assigned","audits_assigned","audits_assigned","audit_failed"},
  {"audit_failed","audit_failed","audit_failed","audit_failed","audit_failed","audit_failed"}};
  for(int a=0;a<6;++a)for(int b=0;b<6;++b){
   QJsonArray jobs;for(const int slot:{a,b})if(states[slot]!="awaiting")jobs.append(QJsonObject{{"state",states[slot]=="expired"?QString("assigned"):states[slot]},{"expired",states[slot]=="expired"}});
   const auto actual=pgn::ui::auditReportPresentation(QJsonObject{{"audited",false},{"jobs",jobs}});
   // Alex, 10 Dec 2026: within the assigned stage, a committed audit shows blue (filled dot); the lane stays the same.
   const bool done=QString(expected[a][b])=="audits_assigned"&&(states[a]=="committed"||states[b]=="committed");
   need(actual.color==(done?pgn::ui::auditStatusPresentation("committed").color:pgn::ui::ticketStagePresentation(expected[a][b]).color),"two-slot report projection differs from native atlas state table");
  }
  const auto qualified=pgn::ui::auditReportPresentation(QJsonObject{{"audited",true},{"jobs",QJsonArray{QJsonObject{{"state","passed"}},QJsonObject{{"state","passed"}}}}});
  need(qualified.color==pgn::ui::ticketStagePresentation("audits_passed").color,"qualified pair must use the passed atlas stage");
 }
 const auto captures=qEnvironmentVariable("PGN_AUDIT_UI_CAPTURE");
 if(!captures.isEmpty()){
  QJsonArray captureLeases,captureReports,captureAudits;
  const QString captureStates[6][2]{{"passed","passed"},{"passed","committed"},{"assigned",""},{"failed","passed"},{"committed","committed"},{"assigned","assigned"}};
  for(int i=0;i<6;++i){auto lease=leases[i].toObject();lease.insert("audited",i==0);captureLeases.append(lease);captureReports.append(reports[i]);QJsonArray auditJobs;for(int slot=0;slot<2;++slot)if(!captureStates[i][slot].isEmpty())auditJobs.append(QJsonObject{{"slot",slot},{"attempt",0},{"state",captureStates[i][slot]}});captureAudits.append(QJsonObject{{"request_id",lease.value("request")},{"audited",i==0},{"jobs",auditJobs}});}
  const QJsonObject capturePage{{"leases",captureLeases},{"reports",captureReports},{"audits",captureAudits},{"genesis",QString(64,'a')},{"bestblockhash",QString(64,'7')},{"height",200},{"active_lease_count",6}};
  NetworkWorkView captureView([capturePage](int,NetworkWorkView::Result consume){consume(capturePage,{});},[](const QString&,NetworkWorkView::Result consume){consume({},"Capture page is complete");});captureView.show();app.processEvents();auto* captureTable=captureView.findChild<QTableWidget*>("pgn-network-ticket-table");need(captureTable&&captureTable->rowCount()==6&&captureTable->item(0,4)->text()=="Passed","capture contains genuine complete passed row");captureTable->setCurrentCell(0,0);captureTable->selectRow(0);captureTable->scrollToItem(captureTable->item(0,0));
  QDir().mkpath(captures);captureView.setStyleSheet("QMainWindow,QWidget{background:#010b10;color:#c9eee7;}"+HorizonWorkspaceControlStyle());
  for(int width:{1366,1920}){captureView.resize(width,900);for(int n=0;n<8;++n)app.processEvents();need(captureView.grab().save(QDir(captures).filePath(QString("network-work-%1.png").arg(width))),"real themed widget capture");}
 }

 // A real widget displays global scientific coverage independently of this page.
 QJsonObject covFrame=page;covFrame.insert("genesis",QString(64,'1'));covFrame.insert("bestblockhash",QString(64,'a'));covFrame.insert("height",200);
 QJsonObject cov{{"genesis",QString(64,'1')},{"bestblockhash",QString(64,'a')},{"height",200},
  {"origin","150000000000000000000"},{"range_width","200000000000000"},
  {"contiguous_end","150000400000000000000"},{"first_missing_index","2"},
  {"first_missing_end","150000600000000000000"},{"validated_ranges",11324},
  {"last_validated_end","152265000000000000000"}};
 covFrame.insert("scientific_coverage",cov);
 covFrame.insert("active_lease_count",11329);
 NetworkWorkView covered([&](int,NetworkWorkView::Result done){done(covFrame,{});},[](const QString&,NetworkWorkView::Result done){done({},"No additional details");});
 qint64 reportedTickets=-1,confirmedTickets=-1;
 covered.onNetworkTicketCounts=[&](qint64 total,qint64 confirmed){reportedTickets=total;confirmedTickets=confirmed;};
 {const auto lease=[](const char* miner,const char* root,int worker=-1){QJsonObject row{{"miner_script",miner}};if(*root)row.insert("report_root",root);if(worker>=0)row.insert("worker",worker);return row;};
  const auto now=NetworkWorkView::atWork(QJsonArray{lease("a","",33),lease("a","",32),lease("a","",0),lease("a","",1),lease("b","",0),lease("b","",32),lease("c","ab",0),lease("","")});
  need(now.miners==2&&now.workers==3,"a card and its next ticket are one worker, two cards of a miner are two");}
 qint64 searching=-1;covered.onNetworkGoldState=[&](const QJsonObject& state){searching=state.value("active_miners").toInteger(-1);};
 covered.resize(1366,900);covered.show();app.processEvents();
 need(searching==NetworkWorkView::atWork(covFrame.value("leases").toArray()).miners,"tab 01 does not get the miners of the grey rows");
 auto* covLabel=covered.findChild<QLabel*>("pgn-scientific-coverage");need(covLabel&&covLabel->accessibleDescription().contains("First unconfirmed ticket: 3"),"actual widget shows first scientific hole, not random ticket ID");
 {const auto* band=static_cast<pgn::ui::CoverageBanner*>(covLabel);QSet<QString> said;static const QRegularExpression raw("[0-9a-f]{12}");
  for(int x=0;x<band->width();x+=10)said.insert(band->explain(x));bool plain=true;for(const auto& t:said)plain&=!raw.match(t).hasMatch()&&t.count('\n')<2;
  need(said.size()==4&&plain,"each part of the band says what it shows in plain words, without a hash or a raw number");}
 need(!covLabel->text().contains("Consecutive from origin"),"the redundant consecutive count left the summary");
 covFrame.insert("next_unissued_tickets",QJsonArray{"4","7","9"});
 for(auto* b:covered.findChildren<QPushButton*>())if(b->text()=="Refresh")b->click();
 app.processEvents();
 need(covLabel->text().contains("Next unissued: 4, 7, 9"),"the summary lists the next unissued tickets");
 need(reportedTickets==11329&&confirmedTickets==11324,"Mining receives the table total and chain-confirmed total from the same page");
 {
  // One click on FIRST MISSING TICKET opens that very ticket, also from My tickets and from the keyboard.
  auto* open=covered.findChild<QPushButton*>("pgn-first-missing-ticket");auto* search=covered.findChild<QLineEdit*>("pgn-work-ticket-search");auto* rows=covered.findChild<QTableWidget*>("pgn-network-ticket-table");
  need(open&&search&&rows&&!open->isEnabled(),"without a way to find a ticket by its number, the button waits");
  covered.setTicketNumberReader([](const QString&,NetworkWorkView::Result done,auto){done({},"Unexpected remote lookup");});
  need(open->isVisible()&&open->isEnabled()&&open->toolTip().contains("lowest ticket"),"the first missing ticket can be opened");
  open->click();app.processEvents();
  need(search->text()=="3"&&rows->rowCount()==1&&rows->item(0,0)->text().contains("3"),"it opens the ticket the chain misses, not the next one to draw");
  open->click();app.processEvents();need(search->text()=="3"&&rows->rowCount()==1,"a second click changes nothing");
  search->clear();app.processEvents();QKeyEvent down(QEvent::KeyPress,Qt::Key_Space,Qt::NoModifier),up(QEvent::KeyRelease,Qt::Key_Space,Qt::NoModifier);
  QApplication::sendEvent(open,&down);QApplication::sendEvent(open,&up);app.processEvents();need(search->text()=="3","and from the keyboard");
  search->clear();app.processEvents();
 }
 if(!captures.isEmpty()){
  covered.setStyleSheet("QWidget{background:#010b10;color:#c9eee7;}"+HorizonWorkspaceControlStyle());
  for(int width:{800,1920,1366}){covered.resize(width,900);for(int n=0;n<8;++n)app.processEvents();covered.resize(width,900);for(int n=0;n<8;++n)app.processEvents();const auto image=covered.grab();need(image.width()==width,"capture must have the advertised actual width");need(image.save(QDir(captures).filePath(QString("coverage-%1.png").arg(width))),"qualified coverage widget capture");}
 }
 {
  // My tickets reads up to four pages: the band and tab 01 are told by the first one, even when the work changes meanwhile.
  const QString genesis(64,'1'),address="tpgn1qpppppppppppppppppppppppppppppppp7vnf67";
  QJsonArray many;for(int n=0;n<100;++n)many.append(QJsonObject{{"request",QString::number(n+1).rightJustified(64,'0')},{"ticket_number",QString::number(n+1)},
      {"start","150000000000000000000"},{"end","150000200000000000000"},{"state","assigned"},{"miner_script","0014"+QString(40,'c')}});
  auto first=covFrame;first.insert("leases",many);first.insert("reports",QJsonArray{});first.insert("audits",QJsonArray{});first.insert("active_lease_count",350);
  const auto band=[](NetworkWorkView& view){return view.findChild<QLabel*>("pgn-scientific-coverage")->text();};
  QList<std::pair<int,NetworkWorkView::Result>> asked;
  NetworkWorkView own([&](int offset,NetworkWorkView::Result done){asked.append({offset,std::move(done)});},[](const QString&,NetworkWorkView::Result done){done({},"no detail");});
  qint64 total=-1,confirmed=-1;int miners=-1;own.onNetworkTicketCounts=[&](qint64 all,qint64 done){total=all;confirmed=done;};
  own.onNetworkGoldState=[&](const QJsonObject& state){miners=state.value("active_miners").toInt(-1);};
  own.setMiningIdentity(genesis,address);own.findChild<QPushButton*>("pgn-work-scope-mine")->click();own.resize(1280,800);own.show();app.processEvents();
  const auto answer=[&](const QJsonObject& page){need(!asked.isEmpty(),"the node is asked");auto next=asked.takeFirst();next.second(page,{});app.processEvents();return next.first;};
  while(!asked.isEmpty()&&total<0)answer(first);
  need(band(own).contains("Confirmed tickets: 11324")&&total==350&&confirmed==11324&&miners==1,"My tickets: the band and tab 01 wait for no other page");
  auto moved=first;moved.insert("bestblockhash",QString(64,'c'));
  while(!asked.isEmpty()&&asked.first().first)answer(moved); // the second page is the one of another moment
  need(band(own).contains("Confirmed tickets: 11324"),"My tickets: a page that changed must not take the band away");
  auto grown=first;auto more=cov;more.insert("validated_ranges",11330);more.insert("last_validated_end","152266000000000000000");grown.insert("scientific_coverage",more);
  own.findChild<QPushButton*>("pgn-work-refresh")->click();app.processEvents();while(!asked.isEmpty()&&asked.first().first==0&&confirmed!=11330)answer(grown);
  need(confirmed==11330&&band(own).contains("Confirmed tickets: 11330"),"My tickets: the band follows the first page of each reading");

  // More than a hundred open tickets: the page only tells the least there are, its band is as exact as ever.
  auto partial=first;partial.remove("active_lease_count");partial.insert("ticket_count_minimum",230);auto held=partial;
  NetworkWorkView crowd([&](int,NetworkWorkView::Result done){done({},"one page only");},[](const QString&,NetworkWorkView::Result done){done({},"no detail");});
  crowd.latestPageReader=[&](int,NetworkWorkView::Result done){done(held,{});};
  crowd.resize(1280,800);crowd.show();app.processEvents();
  need(band(crowd).contains("Confirmed tickets: 11324"),"more than a hundred open tickets: the band is told");
  held.insert("scientific_coverage",more);crowd.findChild<QPushButton*>("pgn-work-refresh")->click();app.processEvents();
  need(band(crowd).contains("Confirmed tickets: 11330"),"more than a hundred open tickets: the band follows the chain");

  // The last page known brings its own band, before the node answers.
  NetworkWorkView early([](int,NetworkWorkView::Result){},[](const QString&,NetworkWorkView::Result){});early.resize(1280,800);early.show();app.processEvents();
  early.showKept(first);need(band(early).contains("Confirmed tickets: 11324"),"the last band known shows with the last tickets known");
 }
 QPushButton* covRefresh=nullptr;for(auto* button:covered.findChildren<QPushButton*>())if(button->text()=="Refresh")covRefresh=button;
 need(covRefresh,"coverage refresh action exists");covFrame.insert("bestblockhash",QString(64,'b'));covRefresh->click();app.processEvents();
 need(covLabel->text()=="The progress of the search shows here as soon as the node gives it","new branch never keeps stale coverage or invents zero");
 need(covered.findChild<QPushButton*>("pgn-first-missing-ticket")->isHidden(),"and offers no ticket of the former one");
 covFrame.remove("scientific_coverage");covRefresh->click();app.processEvents();
 need(covLabel->text()=="The progress of the search shows here as soon as the node gives it","older Core without optional summary keeps an honest unavailable state");
 {
  struct Lookup{QString number;NetworkWorkView::Result callback;std::function<void(QJsonObject)> summary;};
  QVector<Lookup> lookups;int extraDetailReads=0;
  auto currentPage=page;currentPage.insert("height",200);currentPage.insert("bestblockhash",QString(64,'1'));
  currentPage.insert("active_lease_count",201);
  const auto remoteRequest=QString(64,'f');
  const auto anchorGenesis=QString(64,'a');
  const QJsonObject atlasTicket{{"request",remoteRequest},{"ticket_number","102"},
      {"start","1505"},{"end","1510"},{"miner_script","ab"},{"stage","audits_passed"}};
  QJsonObject atlasStages;
  for(const auto* stage:pgn::wallet::AtlasStates)
   atlasStages.insert(stage,QJsonObject{{"tickets",QString(stage)=="audits_passed"?1:0},
       {"positions",QString(stage)=="audits_passed"?"5":"0"}});
  const QJsonObject atlasSample{{"schema","PGN_TICKET_ATLAS_V1"},{"genesis",anchorGenesis},
      {"bestblockhash",QString(64,'2')},{"height",201},{"current_assignments_complete",true},
      {"range_origin","1000"},{"range_limit","2000"},{"ticket_width","5"},
      {"start","1000"},{"end","2000"},{"tracked_assignments",1},{"visible_assignments",1},
      {"details_truncated",false},{"details",QJsonArray{atlasTicket}},{"totals",atlasStages},
      {"bins",QJsonArray{QJsonObject{{"start","1000"},{"end","2000"},{"stages",atlasStages}}}}};
  int heldSeeks=0;bool holdPageSeek=false;QString exactPageError;
  const auto wait=[&]{QEventLoop loop;QTimer::singleShot(260,&loop,&QEventLoop::quit);loop.exec();};
  NetworkWorkView searchable([&](int offset,NetworkWorkView::Result done){
      if(holdPageSeek&&offset>0){++heldSeeks;return;}
      done(currentPage,exactPageError);
    },[&](const QString&,NetworkWorkView::Result done){++extraDetailReads;done({},"Unexpected extra detail request");},
    nullptr,[&](const QString&,const QString&,int,auto done){done(atlasSample,{});});
  searchable.setTicketNumberReader([&](const QString& number,NetworkWorkView::Result done,auto summary){
   lookups.append({number,std::move(done),std::move(summary)});
  });
  searchable.resize(1280,800);searchable.show();app.processEvents();
  auto* field=searchable.findChild<QLineEdit*>("pgn-work-ticket-search");
  auto* result=searchable.findChild<QTableWidget*>("pgn-network-ticket-table");
  QPushButton *reload=nullptr,*copy=nullptr;
  auto* next=searchable.findChild<QToolButton*>("pgn-work-page-next");
  for(auto* button:searchable.findChildren<QPushButton*>()){
   if(button->text()=="Refresh")reload=button;
   if(button->text()=="Copy evidence")copy=button;
  }
  auto* progress=searchable.findChild<QWidget*>("pgn-work-search-progress");
  auto* atlas=static_cast<pgn::ui::TicketAtlasView*>(searchable.findChild<QWidget*>("pgn-ticket-atlas"));
  need(atlas,"same-ticket inspection fixture has the real Atlas callback");
  need(field&&result&&reload&&next&&copy&&progress,"exact-search fixture controls");
  field->setText("ticket 33");
  need(result->rowCount()==1&&result->item(0,0)->text()=="Ticket 33"&&lookups.isEmpty()&&!next->isEnabled(),
       "cached exact lookup did not project one ticket without waiting");
  field->setText("101");
  need(progress->isVisible()&&progress->parentWidget()==result->viewport()&&result->rowCount()==0,
       "the pending search indicator is outside the empty table");
  need(progress->geometry().center()==result->viewport()->rect().center(),
       "the pending search indicator is not centered in the table");
  wait();
  need(lookups.size()==1&&lookups.first().number=="101"&&result->rowCount()==0&&!copy->isEnabled(),"old details remained active in an exact lookup");
  field->setText("102");wait();
  need(lookups.size()==1,"overlapping exact history calls");
  currentPage.insert("height",201);currentPage.insert("bestblockhash",QString(64,'2'));reload->click();wait();
  QJsonObject obsolete{{"height",200},{"bestblockhash",QString(64,'1')},{"leases",QJsonArray{}}};
  auto old=lookups.takeFirst();old.callback(obsolete,{});
  need(lookups.size()==1&&lookups.first().number=="102"&&result->rowCount()==0&&!copy->isEnabled(),"superseded lookup took over current query");
  auto missing=currentPage;
  for(const auto* key:{"leases","audits","reports"})missing.insert(key,QJsonArray{});
  auto latest=lookups.takeFirst();latest.callback(missing,{});
  need(result->rowCount()==0&&!progress->isVisible(),"verified negative did not settle its loading indicator");
  reload->click();wait();
  need(lookups.size()==1&&lookups.first().number=="102","Refresh did not retry the same negative lookup");
  auto match=currentPage;
  auto lease=leases.first().toObject();lease.insert("request",remoteRequest);
  lease.insert("ticket_number","102");lease.insert("start","1505");lease.insert("end","1510");
  auto remoteReport=reports.first().toObject();remoteReport.insert("request_id",remoteRequest);
  auto remoteAudit=audits.first().toObject();remoteAudit.insert("request_id",remoteRequest);
  match.insert("leases",QJsonArray{lease});match.insert("reports",QJsonArray{remoteReport});
  match.insert("audits",QJsonArray{remoteAudit});
  auto fresh=lookups.takeFirst();
  need(atlas->property("pgn_ticket_atlas_snapshot").toJsonObject().value("details").toArray().size()==1,
       "actual Atlas has the off-page assignment before the exact summary");
  const auto markerReads=extraDetailReads;
  atlas->embeddedCommand({{"action","inspect"},{"request",remoteRequest}});
  need(extraDetailReads==markerReads&&result->rowCount()==0&&!copy->isEnabled(),
       "off-page Atlas marker bypassed the active search");
  const auto summaryLease=QJsonObject{{"request",lease.value("request")},{"ticket_number","102"},
     {"start",lease.value("start")},{"end",lease.value("end")},{"stage","audits_passed"}};
  auto summary=currentPage;
  summary.insert("leases",QJsonArray{summaryLease});summary.insert("reports",QJsonArray{});
  summary.insert("audits",QJsonArray{});summary.insert("ticket_search_summary",true);
  auto wrongBranch=summary;
  wrongBranch.insert("bestblockhash",QString(64,'9'));
  fresh.summary(wrongBranch);
  need(result->rowCount()==0&&progress->isVisible()&&!copy->isEnabled(),"a summary from another tip appeared");
  fresh.summary(summary);
  need(result->rowCount()==1&&result->item(0,0)->text()=="Ticket 102"&&!progress->isVisible()&&!copy->isEnabled(),
       "verified range did not show before full details or exposed an action prematurely");
  need(result->item(0,2)->toolTip().contains("have not been loaded"),"summary states that an existing report was not submitted");
  const auto readsBeforeClick=extraDetailReads;
  atlas->embeddedCommand({{"action","inspect"},{"request",remoteRequest}});
  need(!copy->isEnabled()&&extraDetailReads==readsBeforeClick,
       "Atlas click on the same ticket treated the summary as complete");
  result->selectRow(0);
  need(!copy->isEnabled(),"selecting a summary exposed evidence controls");
  const auto unrelated=leases[34].toObject();
  holdPageSeek=true;
  atlas->inspect(unrelated.value("request").toString(),unrelated.value("ticket_number").toString());
  need(heldSeeks==1&&copy->isEnabled(),"a different verified ticket waits for page navigation");
  const auto evidence=searchable.property("pgn_selected_ticket_evidence").toJsonObject();
  result->setCurrentCell(0,0);result->selectRow(0);
  need(!result->item(0,0)->isSelected()&&copy->isEnabled()&&
       evidence.value("leases").toArray().first().toObject().value("request")==unrelated.value("request")&&
       searchable.property("pgn_selected_ticket_evidence").toJsonObject()==evidence,
       "an unverified summary cannot appear selected over unrelated verified evidence");
  holdPageSeek=false;
  fresh.callback(match,{});
  result->clearSelection();result->selectRow(0);
  need(result->rowCount()==1&&result->item(0,0)->text()=="Ticket 102"&&!progress->isVisible()&&copy->isEnabled()&&
       searchable.property("pgn_selected_ticket_evidence").toJsonObject().value("leases").toArray().first().toObject().value("request")==remoteRequest,
       "fresh assignment and its exact evidence did not replace the negative result");
  field->clear();
  field->setText("102");
  need(result->rowCount()==1&&result->item(0,0)->text()=="Ticket 102"&&copy->isEnabled()&&
       !progress->isVisible()&&lookups.isEmpty(),
       "an already verified off-page ticket must render synchronously at the same tip");
  reload->click();wait();
  need(lookups.size()==1&&lookups.front().number=="102",
       "explicit refresh must revalidate even a cached off-page ticket");
  lookups.takeFirst().callback(match,{});
  field->clear();
  searchable.setTicketCacheAnchorValidator([](const QJsonObject&){return false;});
  field->setText("102");
  need(result->rowCount()==0&&progress->isVisible()&&!copy->isEnabled(),
       "a cache hit at a lagging page tip must wait for the latest Core anchor");
  field->clear();
  searchable.setTicketCacheAnchorValidator({});
  exactPageError="Fixture Core unavailable";
  reload->click();app.processEvents();
  field->setText("102");
  need(result->rowCount()==0&&progress->isVisible()&&!copy->isEnabled(),
       "a failed Core refresh must retire the exact cache");
  field->clear();
  exactPageError.clear();
  currentPage.insert("height",202);currentPage.insert("bestblockhash",QString(64,'3'));
  currentPage.insert("reports",QJsonArray{});currentPage.insert("audits",QJsonArray{});
  reload->click();app.processEvents();
  field->setText("102");
  need(result->rowCount()==0&&progress->isVisible()&&!copy->isEnabled(),
       "an old-tip off-page ticket must not be reused as current evidence");
  field->setText("ticket 33");
  need(result->rowCount()==0&&progress->isVisible()&&!copy->isEnabled(),
       "an incomplete on-page ticket reused old detail evidence");
  wait();
  need(lookups.size()==1&&lookups.front().number=="33",
       "an incomplete on-page match did not issue exactly one explicit lookup");
  const auto beforeMapClicks=extraDetailReads;
  atlas->inspect(leases[32].toObject().value("request").toString(),"33");
  need(extraDetailReads==beforeMapClicks&&!copy->isEnabled(),
       "Atlas bypassed the pending complete lookup for the same visible ticket");
  atlas->inspect(leases[35].toObject().value("request").toString(),"36");
  need(extraDetailReads==beforeMapClicks+1,"an unrelated Atlas selection was blocked during a search");
 }
 {// One stage mapping: a ticket in each stage has the same colour in the ticket bar and in the table,
  // even where the native atlas lists that ticket in another stage (table page is the newer view).
  const auto genesis=QString(64,'a');
  const auto request=[](int n){return QString::number(0x500+n,16).rightJustified(64,'0');};
  const auto job=[](int slot,const char* state,bool expired=false){
   return QJsonObject{{"slot",slot},{"attempt",0},{"state",state},{"expired",expired}};};
  struct Case{const char* stage;QJsonObject audit;bool submitted;};
  const QList<Case> cases{
   {"assigned",{},false},
   {"pending_audits",QJsonObject{{"audited",false},{"jobs",QJsonArray{}}},true},
   {"pending_audits",QJsonObject{{"audited",false},{"jobs",QJsonArray{job(0,"assigned",true)}}},true},
   {"audits_assigned",QJsonObject{{"audited",false},{"jobs",QJsonArray{job(0,"assigned")}}},true},
   {"audits_assigned",QJsonObject{{"audited",false},{"jobs",QJsonArray{job(0,"committed"),job(1,"assigned",true)}}},true},
   {"audits_assigned",QJsonObject{{"audited",false},{"jobs",QJsonArray{job(0,"passed"),job(1,"assigned",true)}}},true},
   {"audits_passed",QJsonObject{{"audited",true},{"jobs",QJsonArray{job(0,"passed"),job(1,"passed")}}},true},
   {"audit_failed",QJsonObject{{"audited",false},{"jobs",QJsonArray{job(0,"failed"),job(1,"committed")}}},true}};
  QJsonArray stageLeases,stageAudits;
  for(int n=0;n<cases.size();++n){
   QJsonObject lease{{"request",request(n)},{"ticket_number",QString::number(n+1)},
       {"start",QString::number(1000+5*n)},{"end",QString::number(1005+5*n)},{"issued",n}};
   if(cases[n].submitted)lease.insert("report_root",QString(64,'c'));
   stageLeases.append(lease);
   if(!cases[n].audit.isEmpty()){auto audit=cases[n].audit;audit.insert("request_id",request(n));stageAudits.append(audit);}
  }
  const QJsonObject stagePage{{"leases",stageLeases},{"reports",QJsonArray{}},{"audits",stageAudits},{"genesis",genesis},
      {"bestblockhash",QString(64,'b')},{"height",150},{"active_lease_count",stageLeases.size()}};
  // The native atlas still reports the committed ticket (index 4) as awaiting its audits.
  QJsonObject nativeStages;
  for(const auto* stage:pgn::wallet::AtlasStates)
   nativeStages.insert(stage,QJsonObject{{"tickets",QString(stage)=="pending_audits"?1:0},{"positions",QString(stage)=="pending_audits"?"5":"0"}});
  const QJsonObject nativeAtlas{{"schema","PGN_TICKET_ATLAS_V1"},{"genesis",genesis},
      {"bestblockhash",QString(64,'b')},{"height",150},{"current_assignments_complete",true},
      {"range_origin","1000"},{"range_limit","2000"},{"ticket_width","5"},
      {"start","1000"},{"end","2000"},{"tracked_assignments",1},{"visible_assignments",1},
      {"details_truncated",false},{"details",QJsonArray{QJsonObject{{"request",request(4)},{"ticket_number","5"},
          {"start","1020"},{"end","1025"},{"miner_script","ab"},{"stage","pending_audits"}}}},{"totals",nativeStages},
      {"bins",QJsonArray{QJsonObject{{"start","1000"},{"end","2000"},{"stages",nativeStages}}}}};
  NetworkWorkView staged([&](int,NetworkWorkView::Result done){done(stagePage,{});},
    [](const QString&,NetworkWorkView::Result done){done({},"Detail omitted");},
    nullptr,[&](const QString&,const QString&,int,auto done){done(nativeAtlas,{});});
  staged.resize(1280,800);staged.show();
  for(int n=0;n<20;++n)app.processEvents();
  auto* stagedTable=staged.findChild<QTableWidget*>("pgn-network-ticket-table");
  auto* bar=static_cast<pgn::ui::TicketAtlasView*>(staged.findChild<QWidget*>("pgn-ticket-atlas"));
  need(stagedTable&&bar&&stagedTable->rowCount()==cases.size(),"every staged ticket has a table row");
  bar->embed();for(int n=0;n<20;++n)app.processEvents();
  need(!bar->property("pgn_ticket_atlas_snapshot").toJsonObject().isEmpty(),"the bar read its native atlas");
  const auto projected=staged.auditProjection(stageAudits,&staged).value("__atlas").toObject();
  need(!projected.isEmpty(),"the embedded bar received its atlas");
  QHash<QString,QString> palette;
  for(const auto& entry:projected.value("stage_palette").toArray())
   palette.insert(entry.toObject().value("stage").toString(),entry.toObject().value("color").toString());
  QHash<QString,QString> railStage;
  for(const auto& entry:projected.value("ticket_stages").toArray())
   railStage.insert(entry.toObject().value("request").toString(),entry.toObject().value("stage").toString());
  const auto reportStages=projected.value("report_stages").toObject();
  for(int n=0;n<cases.size();++n){
   int row=-1;for(int r=0;r<stagedTable->rowCount();++r)if(stagedTable->item(r,0)->data(Qt::UserRole).toString()==request(n))row=r;
   need(row>=0,"staged ticket row present");
   const auto tableColor=stagedTable->item(row,4)->foreground().color();
   // Alex, 10 Dec 2026: an assigned report with a live committed audit is blue (filled dot).
   bool committed=false;for(const auto& j:cases[n].audit.value("jobs").toArray())committed|=j.toObject().value("state").toString()=="committed"&&!j.toObject().value("expired").toBool();
   const bool blue=QString(cases[n].stage)=="audits_assigned"&&committed;
   need(tableColor==(blue?pgn::ui::auditStatusPresentation("committed").color:pgn::ui::ticketStagePresentation(cases[n].stage).color),"table shows the expected stage colour");
   need(railStage.value(request(n))==cases[n].stage,"embedded bar receives the table's stage");
   // Same lane, and the same colour as the table: a committed ticket is blue on the rail too (Alex, 18 Dec 2026).
   const QColor laneColor=tableColor;
   QString shade;for(const auto& entry:projected.value("ticket_stages").toArray())if(entry.toObject().value("request")==request(n))shade=entry.toObject().value("shade").toString();
   need(QColor(palette.value(shade.isEmpty()?railStage.value(request(n)):shade))==laneColor,"embedded bar colour differs from the table colour");
   need(bar->ticketColor(request(n))==laneColor,"drawn bar colour differs from the table colour");
   if(!cases[n].audit.isEmpty())
    need(QColor(palette.value(reportStages.value(request(n)).toString()))==pgn::ui::ticketStagePresentation(cases[n].stage).color,"live sample stage differs from the table");
  }
 }
 // A ticket without a Gold (chains that audit every ticket, 093328ec on): its report and audit carry their own audit
 // key in request_id and the ticket in ticket_request. Its row must show the audit, never "Status unavailable".
 {auto keyed=page;auto keyedLeases=keyed.value("leases").toArray();auto r=keyed.value("reports").toArray();auto a=keyed.value("audits").toArray();
  auto lease0=keyedLeases[0].toObject();lease0.insert("audited",false);lease0.remove("stage");keyedLeases[0]=lease0;keyed.insert("leases",keyedLeases);
  const auto ticketRequest=lease0.value("request").toString();const QString auditKey(64,'9');
  auto rep=r[0].toObject();rep.insert("request_id",auditKey);rep.insert("ticket_request",ticketRequest);rep.insert("gold",false);r[0]=rep;
  const QJsonArray passedJobs{QJsonObject{{"slot",0},{"attempt",0},{"state","passed"}},QJsonObject{{"slot",1},{"attempt",0},{"state","passed"}}};
  a[0]=QJsonObject{{"request_id",auditKey},{"ticket_request",ticketRequest},{"report_kind","ticket"},{"audited",true},{"jobs",passedJobs}};
  keyed.insert("reports",r);keyed.insert("audits",a);
  NetworkWorkView noGold([keyed](int,NetworkWorkView::Result done){done(keyed,{});},[](const QString&,NetworkWorkView::Result done){done({},"Complete page");});
  noGold.resize(1280,800);noGold.show();app.processEvents();
  auto* noGoldTable=noGold.findChild<QTableWidget*>("pgn-network-ticket-table");
  need(noGoldTable&&noGoldTable->item(0,4)->text()=="Passed","a ticket without a Gold, audited under its own audit key, shows its audits passed");}

 // Alex 20 Dec 2026, 23:45: All tickets <-> My tickets is instant, even while the node is slow to answer.
 {
  const QString genesis="61589578f155ffb8dd337592e76a11519a726e7154845296afd6a4e18180b37c";
  const QString address="tpgn1qpppppppppppppppppppppppppppppppp7vnf67";
  const QString owner="00140842108421084210842108421084210842108421",other="0014"+QString(40,'c');
  QJsonArray rows;
  for(int n=0;n<3;++n)rows.append(QJsonObject{{"request",QString::number(n+1).rightJustified(64,'0')},{"ticket_number",QString::number(n+1)},
      {"start","150000000000000000000"},{"end","150000200000000000000"},{"state","reported"},{"miner_script",n==1?owner:other}});
  const QJsonObject page{{"genesis",genesis},{"bestblockhash",QString(64,'b')},{"height",2},{"active_lease_count",3},{"leases",rows},{"reports",QJsonArray{}},{"audits",QJsonArray{}}};
  QList<NetworkWorkView::Result> waiting;
  NetworkWorkView slow([&](int,NetworkWorkView::Result done){waiting.append(std::move(done));},[](const QString&,NetworkWorkView::Result done){done({},"no detail");});
  slow.setMiningIdentity(genesis,address);slow.resize(1280,800);slow.show();app.processEvents();
  while(!waiting.isEmpty()){auto done=waiting.takeFirst();done(page,{});app.processEvents();}
  auto* table=slow.findChild<QTableWidget*>("pgn-network-ticket-table");
  const auto busy=[&]{for(auto* b:slow.findChildren<QPushButton*>())if(b->text().startsWith("Reading tickets"))return true;return false;};
  need(table&&table->rowCount()==3,"all the network's tickets are read");
  slow.findChild<QPushButton*>("pgn-work-scope-mine")->click();app.processEvents();
  need(table->rowCount()==1&&table->item(0,0)->text().contains("2")&&!busy(),"My tickets shows my ticket at once, before the node answers");
  slow.findChild<QPushButton*>("pgn-work-scope-all")->click();app.processEvents();
  need(table->rowCount()==3&&!busy(),"All tickets comes back at once");
  while(!waiting.isEmpty()){auto done=waiting.takeFirst();done(page,{});app.processEvents();}
  need(table->rowCount()==3,"the background read keeps the same page");
 }

 // Alex 21 Dec 2026, 00:45: pages 2, 3 then 4 clicked while the table was loading; the pager showed 4 and the
 // table kept page 1. The last page asked must be the page shown, whatever order the slow answers arrive in.
 {
  const QString genesis="61589578f155ffb8dd337592e76a11519a726e7154845296afd6a4e18180b37c";
  constexpr int Total=2001;
  const auto pageAt=[&](int offset){
   QJsonArray rows;
   for(int n=offset;n<std::min(Total,offset+100);++n){const int number=Total-n;
    rows.append(QJsonObject{{"request",QString::number(number).rightJustified(64,'0')},{"ticket_number",QString::number(number)},
      {"start","150000000000000000000"},{"end","150000200000000000000"},{"state","reported"},{"miner_script","0014"+QString(40,'c')}});}
   return QJsonObject{{"genesis",genesis},{"bestblockhash",QString(64,'b')},{"height",2},{"active_lease_count",Total},
                      {"lease_offset",offset},{"leases",rows},{"reports",QJsonArray{}},{"audits",QJsonArray{}}};
  };
  QList<QPair<int,NetworkWorkView::Result>> held;QList<QPair<QString,NetworkWorkView::Result>> details;
  NetworkWorkView paging([&](int offset,NetworkWorkView::Result done){held.append({offset,std::move(done)});},
                         [&](const QString& id,NetworkWorkView::Result done){details.append({id,std::move(done)});});
  paging.resize(1280,800);paging.show();app.processEvents();
  auto* table=paging.findChild<QTableWidget*>("pgn-network-ticket-table");
  auto* pager=static_cast<pgn::ui::TablePager*>(paging.findChild<QWidget*>("pgn-work-pager"));
  need(table&&pager&&!held.isEmpty(),"paging view reads its first page");
  const auto answerAll=[&](bool newestFirst){
   for(int round=0;round<50&&!held.isEmpty();++round){
    auto next=newestFirst?held.takeLast():held.takeFirst();next.second(pageAt(next.first),{});app.processEvents();}
  };
  const auto firstTicket=[&]{return table->rowCount()?table->item(0,0)->text():QString{};};
  // Clicked during the very first load.
  pager->onPage(1);app.processEvents();pager->onPage(2);app.processEvents();pager->onPage(3);app.processEvents();
  answerAll(false);
  std::printf("paging first load: pager %d, first row %s, waiting %lld\n",pager->page(),qPrintable(firstTicket()),qint64(held.size()));
  need(pager->page()==3&&firstTicket().contains(QString::number(Total-300)),"pages clicked during the first load end on page 4");
  {auto* total=paging.findChild<QLabel*>("pgn-work-page-total");std::printf("paging total label: '%s' width %d hint %d x %d\n",qPrintable(total->text()),total->width(),total->sizeHint().width(),total->x());
   need(total->text()=="21 pages"&&total->width()>=total->sizeHint().width(),"the page total is whole");}
  // Clicked while a page read is in flight, answers in reverse order.
  pager->onPage(0);app.processEvents();answerAll(false);
  pager->onPage(1);app.processEvents();pager->onPage(2);app.processEvents();pager->onPage(3);app.processEvents();
  answerAll(true);
  std::printf("paging reverse answers: pager %d, first row %s\n",pager->page(),qPrintable(firstTicket()));
  need(pager->page()==3&&firstTicket().contains(QString::number(Total-300)),"pages clicked during a read end on page 4");
  // The ticket selected on page 1 answers its details late, after the user went to page 4.
  std::printf("paging details waiting: %lld\n",qint64(details.size()));
  for(int round=0;round<20&&!details.isEmpty();++round){
   auto next=details.takeFirst();const int number=next.first.toInt();
   const QJsonObject lease{{"request",next.first},{"ticket_number",QString::number(number)},{"start","150000000000000000000"},
     {"end","150000200000000000000"},{"state","reported"},{"miner_script","0014"+QString(40,'c')},{"work_page_offset",Total-number}};
   next.second(QJsonObject{{"genesis",genesis},{"bestblockhash",QString(64,'b')},{"height",2},{"leases",QJsonArray{lease}},
     {"reports",QJsonArray{}},{"audits",QJsonArray{}}},{});app.processEvents();
   answerAll(false);
  }
  std::printf("paging after late details: pager %d, first row %s\n",pager->page(),qPrintable(firstTicket()));
  need(pager->page()==3&&firstTicket().contains(QString::number(Total-300)),"a late detail of the page-1 selection never pulls the user back");
 }

 // Filtering by the mining identity must retain proof conflicts, including on an unselected row.
 {
  const QString genesis="61589578f155ffb8dd337592e76a11519a726e7154845296afd6a4e18180b37c";
  const QString address="tpgn1qpppppppppppppppppppppppppppppppp7vnf67";
  const QString owner="00140842108421084210842108421084210842108421",other="0014"+QString(40,'c');
  QJsonArray rows,proofs,checks;
  for(int n=0;n<2;++n){
   const auto id=QString::number(n+1).rightJustified(64,'0');
   rows.append(QJsonObject{{"request",id},{"ticket_number",QString::number(n+1)},{"start","150000000000000000000"},
                           {"end","150000200000000000000"},{"state","reported"},{"miner_script",owner},{"report_root",QString(64,'c')}});
   proofs.append(QJsonObject{{"request_id",id},{"miner_script",owner},{"report_root",QString(64,'c')},{"height",1}});
   checks.append(QJsonObject{{"request_id",id},{"certified_owner",owner},{"audited",true},{"jobs",QJsonArray{}}});
  }
  int reads=0;
  QString tip(64,'b');
  NetworkWorkView mine([&](int,NetworkWorkView::Result done){
   done(QJsonObject{{"genesis",genesis},{"bestblockhash",tip},{"height",2},{"active_lease_count",2},
                    {"leases",rows},{"reports",proofs},{"audits",checks}},{});
  },[&](const QString&,NetworkWorkView::Result done){++reads;done({},"Unexpected detail lookup");});
  mine.setMiningIdentity(genesis,address);
  mine.resize(1280,800);mine.show();app.processEvents();
  auto* filter=mine.findChild<QPushButton*>("pgn-work-scope-mine");
  auto* visible=mine.findChild<QTableWidget*>("pgn-network-ticket-table");
  QPushButton* reload=nullptr;
  for(auto* b:mine.findChildren<QPushButton*>())if(b->text()=="Refresh")reload=b;
  need(filter&&visible&&reload&&filter->text()=="My tickets","my tickets controls");
  filter->click();app.processEvents();
  const auto evidence=[&](){return mine.property("pgn_selected_ticket_evidence").toJsonObject();};
  const auto refreshMine=[&](){reload->click();app.processEvents();};
  need(evidence().isEmpty()&&visible->selectedItems().isEmpty(),"My tickets chose a ticket for the reader");visible->selectRow(0);app.processEvents();
  need(visible->rowCount()==2&&!evidence().isEmpty()&&reads==0,"my tickets control evidence");
  for(int n=0;n<2;++n){auto row=rows[n].toObject();row.insert("report_root",QString(64,'d'));rows[n]=row;}
  refreshMine();
  std::cout<<"My tickets discordant roots, detail reads="<<reads<<" evidence="<<!evidence().isEmpty()<<'\n';
  need(reads==0&&evidence().isEmpty(),"My tickets selected and prefetched roots must not trigger ambiguous detail");

  // The number reader uses the atlas, independently of the ordinary detail reader.
  auto* search=mine.findChild<QLineEdit*>("pgn-work-ticket-search");
  need(search!=nullptr,"ticket number search");
  const auto delay=[&](){QEventLoop loop;QTimer::singleShot(180,&loop,&QEventLoop::quit);loop.exec();};
  auto external=[&](QString number,QString tip){
   const auto id=number.rightJustified(64,'0');
   auto lease=rows[0].toObject(),proof=proofs[0].toObject(),audit=checks[0].toObject();
   lease.insert("ticket_number",number);lease.insert("request",id);lease.insert("report_root",QString(64,'c'));
   proof.insert("request_id",id);audit.insert("request_id",id);
   return QJsonObject{{"genesis",genesis},{"bestblockhash",tip},{"height",2},
                      {"leases",QJsonArray{lease}},{"reports",QJsonArray{proof}},{"audits",QJsonArray{audit}}};
  };
  int numbers=0;
  NetworkWorkView::Result late;
  std::function<void(QJsonObject)> preview;
  mine.setTicketNumberReader([&](const QString& number,auto done,auto summary){
   ++numbers;
   if(number=="3"){late=std::move(done);preview=std::move(summary);return;}
   done(external(number,tip),{});
  });
  search->setText("1");delay();
  const auto inspected=evidence().value("reports").toArray();
  const auto selectedRoot=inspected.isEmpty()?QString{}:inspected.first().toObject().value("report_root").toString().left(4);
  std::cout<<"After number 1, number reads="<<numbers<<" detail reads="<<reads<<" page root="<<rows[0].toObject().value("report_root").toString().left(4).toStdString()<<" shown root="<<selectedRoot.toStdString()<<" evidence="<<!evidence().isEmpty()<<std::endl;
  need(evidence().isEmpty()&&numbers==0&&visible->rowCount()==0,"number lookup restored conflicting proof");

  rows[0]=external("1",tip).value("leases").toArray().first();refreshMine();
  need(numbers==0&&visible->rowCount()==1&&!evidence().isEmpty(),"number recovers after coherent refresh");
  search->setText("3");delay();
  need(numbers==1&&bool(late),"off-page number requested");
  const auto answer=external("3",tip);
  late(answer,{});app.processEvents();
  need(visible->rowCount()==1&&evidence().value("leases")==answer.value("leases"),"off-page number opens");
  refreshMine();delay();
  need(numbers==2,"manual refresh bypasses number cache");
  auto mismatch=answer.value("leases").toArray().first().toObject();
  mismatch.insert("report_root",QString(64,'d'));rows[0]=mismatch;
  proofs[0]=answer.value("reports").toArray().first();checks[0]=answer.value("audits").toArray().first();
  refreshMine();
  auto loading=answer;loading.insert("ticket_search_summary",true);
  preview(loading);late(answer,{});delay();
  need(numbers==2&&visible->rowCount()==0&&evidence().isEmpty(),"late summary and exact proof cannot undo a conflict");
  tip=QString(64,'f');rows[0]=answer.value("leases").toArray().first();refreshMine();
  need(visible->rowCount()==1&&evidence().value("bestblockhash")==tip,"same-height replacement branch restores its own evidence");
  search->setText("1");
  const auto restored=external("1",tip);
  rows[0]=restored.value("leases").toArray().first();proofs[0]=restored.value("reports").toArray().first();checks[0]=restored.value("audits").toArray().first();
  refreshMine();search->clear();app.processEvents();
  need(evidence().isEmpty()&&visible->selectedItems().isEmpty(),"an emptied search chose a ticket for the reader");visible->selectRow(0);app.processEvents();
  need(reads==0&&evidence().value("leases")==restored.value("leases"),"restore selection of ticket 1 for the owner checks");
  for(int n=0;n<2;++n){auto row=rows[n].toObject();row.insert("report_root",QString(64,'c'));rows[n]=row;}
  auto wrong=checks[0].toObject();wrong.insert("certified_owner",other);const auto original=checks[0].toObject();
  checks[0]=wrong;refreshMine();
  need(reads==0&&evidence().isEmpty(),"My tickets audit from another owner cannot replace missing evidence");
  checks.append(original);refreshMine();
  need(reads==0&&evidence().value("audits").toArray()==QJsonArray{original},"compatible audit wins over rival");
  proofs=QJsonArray{};refreshMine();
  need(reads>0,"My tickets still reads genuinely omitted details");
 }
 // The state beside Refresh: whole facts from the first word on, never a sentence cut on its left.
 for(const auto& [state,why]:{std::pair{pgn::ui::NodePresence::Is::Silent,QString{}},
     std::pair{pgn::ui::NodePresence::Is::Absent,QString("Core stopped with code 3221225781 while it opened the blocks of this chain")}}){
  const auto trouble=pgn::ui::NodePresence::trouble(state,why);
  NetworkWorkView quiet([](int,NetworkWorkView::Result){},[](const QString&,NetworkWorkView::Result){});
  quiet.initialPageReady=[](const QJsonObject&){return false;};quiet.nodeTrouble=[trouble]{return trouble;};
  quiet.resize(1280,800);quiet.show();for(int n=0;n<6;++n)app.processEvents();
  auto* slot=quiet.findChild<QStackedWidget*>("pgn-network-status-slot");const auto* said=slot?qobject_cast<QLabel*>(slot->currentWidget()):nullptr;
  need(said&&said->text().startsWith("The node"),"the state of the node starts with its first word");
  need(said->fontMetrics().horizontalAdvance(said->text())<=slot->width(),"the state of the node fits beside Refresh");
  const auto facts=QString(trouble).replace(", ",QString::fromUtf8(" \u00b7 "));
  need(said->text()==facts||said->toolTip().contains(facts),"what the place does not hold is in the tooltip");
 }
 // The proofs of the right column are never cut (Alex, 13 Dec 2026): each goes on to the next line, its row grows with it,
 // also when the column is made narrow. The tooltip and Ctrl+C give the exact value.
 {
  const auto id=QString(64,'1'),block=QString("1ecc474742682015").repeated(4),auditKey=QString("e20cacf2437b94cc").repeated(4);
  const QJsonObject ticket{{"request",id},{"audit_request",auditKey},{"ticket_number","3714"},{"start","150928250000000000000"},{"end","150928500000000000000"},{"state","reported"},{"report_root",QString(64,'c')},{"miner_script","0014"+QString(40,'2')}};
  const QJsonObject report{{"request_id",id},{"report_root",QString(64,'c')},{"block",block},{"height",874},{"commitment_height",874},{"commitment_block",block}};
  const QJsonObject proofs{{"genesis",QString(64,'a')},{"bestblockhash",QString(64,'b')},{"height",874},{"active_lease_count",1},{"leases",QJsonArray{ticket}},{"reports",QJsonArray{report}},
      {"audits",QJsonArray{QJsonObject{{"request_id",id},{"audited",true},{"jobs",QJsonArray{QJsonObject{{"slot",0},{"attempt",0},{"state","passed"},{"actor","0014"+QString(40,'4')}}}}}}}};
  NetworkWorkView panel([&](int,NetworkWorkView::Result done){done(proofs,{});},[&](const QString&,NetworkWorkView::Result done){done(proofs,{});});
  const auto settle=[&]{QElapsedTimer wait;wait.start();while(wait.elapsed()<200)app.processEvents(QEventLoop::AllEvents,20);};
  panel.resize(1280,800);panel.show();settle();
  panel.findChild<QTableWidget*>("pgn-network-ticket-table")->selectRow(0);settle();
  auto* fields=panel.findChild<QTreeWidget*>("pgn-network-ticket-evidence");
  need(fields->textElideMode()==Qt::ElideNone,"no value of the evidence is shortened");
  const auto whole=[&](const char* when){
   int proofsSeen=0,severalLines=0;const auto metrics=fields->fontMetrics();const int width=fields->columnWidth(1)-8;
   for(QTreeWidgetItemIterator at(fields);*at;++at){
    const auto value=(*at)->text(1);const auto place=fields->visualItemRect(*at);if(!pgn::ui::isProofValue(value)||place.isEmpty())continue;
    ++proofsSeen;QString shown;for(qsizetype n=0;n<value.size();n+=8){if(n)shown+=QChar(0x200B);shown+=value.mid(n,8);}
    severalLines+=place.height()*2>metrics.height()*3;
    need(place.height()>=metrics.boundingRect(QRect(0,0,width,100000),Qt::TextWordWrap,shown).height(),when);
    need((*at)->toolTip(1)==value,"a proof is whole in its tooltip");
   }
   need(proofsSeen>=4&&severalLines>=2,when);
  };
  whole("every line of a proof has its room");
  auto* sides=qobject_cast<QSplitter*>(fields->parentWidget());need(sides,"the evidence is beside the table");
  sides->setSizes({5000,1});settle();whole("a narrow column keeps every digit");
  int seen=0;
  for(QTreeWidgetItemIterator at(fields);*at;++at){
   if((*at)->text(0)=="Audit confirming block"){
    ++seen;fields->setCurrentItem(*at,1);QKeyEvent copy(QEvent::KeyPress,Qt::Key_C,Qt::ControlModifier);QApplication::sendEvent(fields,&copy);
    need(QApplication::clipboard()->text()==block,"Ctrl+C takes the exact block");
   }
   if((*at)->text(0)=="Audit key"){++seen;need((*at)->text(1)==auditKey,"the audit key is kept exact");}
  }
  need(seen==2,"the proofs of the audit are there");
 }
 std::cout<<"PASS "<<checks<<" real NetworkWorkView checks;completepage100selections/0detailRPC,partialpageboundedprefetch/exactfallback,stable row+detail identities across advancing anchors,real audit delta,selection and transport recovery,distinct95bitbounds/sharedauditquantity,responsivecompactrows\n";return 0;
 }catch(const std::exception& e){std::cerr<<"FAIL after "<<checks<<": "<<e.what()<<'\n';return 1;}}
