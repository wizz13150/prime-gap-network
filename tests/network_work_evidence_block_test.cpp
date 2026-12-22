// Tab 02, the evidence panel right of the table, across a new block (Alex, 22 Dec 2026: "it reloads very, very
// violently at each block"). A real NetworkWorkView, offscreen, fed a page; a ticket is selected, one of its audits is
// opened, the panel is scrolled and a row is chosen; then a new block arrives. Every 10 ms the panel is read and drawn:
// how many rows it holds, whether they are the same objects, its scroll, what is open and chosen, and what its model
// says it did (rows removed, inserted, changed). The pictures go in a strip, the numbers in a JSON file.
//
//   pgn-network-work-evidence-block-test <folder> <name> [check]
//
// With "check", the run fails unless a new block only changes values in place.
#include "ui/network_work_view.h"
#include "ui/panel_style.h"
#include "ui/render/horizon_workspace_style.h"
#include <QDir>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QPainter>
#include <QScrollBar>
#include <QSet>
#include <QTimer>
#include <cstdio>
#include <functional>
#include <memory>
using pgn::ui::NetworkWorkView;
namespace {
QString hex(int n){return QString::number(n,16).rightJustified(64,'0');}
}
int main(int argc,char** argv){
    QApplication app(argc,argv);app.setStyleSheet(pgn::ui::dataPanelStyle());
    if(argc<3){std::printf("usage: %s <folder> <name> [check]\n",argv[0]);return 2;}
    QDir folder(QString::fromLocal8Bit(argv[1]));folder.mkpath(".");const QString name=QString::fromLocal8Bit(argv[2]);
    const bool check=argc>3&&QString::fromLocal8Bit(argv[3])=="check";
    int failures=0;QJsonObject report;
    const auto need=[&](bool ok,const QString& why){report.insert("check: "+why,ok);if(!ok){++failures;std::printf("FAIL %s\n",qPrintable(why));}};

    // 100 tickets on the page. Ticket 10 has its report and audits on the page; ticket 20 has a report whose audits the
    // page does not carry, so its evidence is read on its own, as the real Core does for many tickets.
    QJsonArray leases,reports,audits;
    for(int i=1;i<=100;++i){
        const auto id=hex(i);
        leases.append(QJsonObject{{"request",id},{"ticket_number",QString::number(1000+i)},{"start",QString::number(150000000000LL+i*1000)},
                                  {"end",QString::number(150000000000LL+i*1000+1000)},{"state","reported"},{"issued",i},{"report_root",QString(64,'c')},
                                  {"miner_script","0014"+QString(40,'2')},{"reward_script","0014"+QString(40,'3')}});
        reports.append(QJsonObject{{"request_id",id},{"report_root",QString(64,'c')},{"block",QString(64,'d')},{"height",120}});
        if(i!=20)audits.append(QJsonObject{{"request_id",id},{"jobs",QJsonArray{
            QJsonObject{{"slot",0},{"attempt",0},{"state","assigned"},{"actor","0014"+QString(40,'4')}},
            QJsonObject{{"slot",1},{"attempt",0},{"state","assigned"},{"actor","0014"+QString(40,'5')}}}}});
    }
    int height=150;QString tip=QString(64,'b');
    QJsonObject page;
    const auto rebuildPage=[&]{page=QJsonObject{{"leases",leases},{"reports",reports},{"audits",audits},{"genesis",QString(64,'a')},
                                                {"bestblockhash",tip},{"height",height},{"active_lease_count",100}};};
    rebuildPage();
    // The separate read of one ticket takes a moment, as an RPC does.
    const auto detailOf=[&](const QString& id){
        QJsonObject value{{"genesis",QString(64,'a')},{"bestblockhash",tip},{"height",height}};
        for(const auto& item:leases)if(item.toObject().value("request")==id)value.insert("leases",QJsonArray{item});
        for(const auto& item:reports)if(item.toObject().value("request_id")==id)value.insert("reports",QJsonArray{item});
        value.insert("audits",QJsonArray{QJsonObject{{"request_id",id},{"jobs",QJsonArray{
            QJsonObject{{"slot",0},{"attempt",0},{"state","assigned"},{"actor","0014"+QString(40,'6')}}}}}});
        return value;};
    NetworkWorkView view([&](int,NetworkWorkView::Result consume){consume(page,{});},
                         [&](const QString& id,NetworkWorkView::Result consume){QTimer::singleShot(250,&app,[=]{consume(detailOf(id),{});});},
                         nullptr,[](const QString&,const QString&,int,auto done){done(QJsonObject{},QStringLiteral("no ticket bar in this replay"));});
    // The merits and rosettes of each ticket, as the Wallet explorer reads them from the chain.
    QHash<QString,NetworkWorkView::TicketRewards> merits;
    for(int i=1;i<=100;++i)merits.insert(QString::number(1000+i),NetworkWorkView::TicketRewards{{i%3,i%2,0,0},i%5?0.5+i/1000.0:-1});
    view.readTicketRewards=[&](const QString& number){return merits.value(number);};
    view.setStyleSheet(HorizonWorkspaceControlStyle());
    view.resize(1280,470);view.show();for(int i=0;i<20;++i)app.processEvents();
    auto* table=view.findChild<QTableWidget*>("pgn-network-ticket-table");auto* tree=view.findChild<QTreeWidget*>("pgn-network-ticket-evidence");
    QPushButton* refresh=nullptr;for(auto* b:view.findChildren<QPushButton*>())if(b->objectName()=="pgn-work-refresh")refresh=b;
    if(!table||!tree||!refresh){std::printf("FAIL tab 02 controls not found\n");return 3;}
    view.rewardsRead();for(int i=0;i<10;++i)app.processEvents();
    // The table's own model: what a new block makes it do.
    auto* cells=table->model();
    QSet<QPair<int,int>> touchedCells;int tableCells=0,tableInserted=0,tableRemoved=0,tableLayouts=0,tableResets=0;
    QObject::connect(cells,&QAbstractItemModel::dataChanged,&app,[&](const QModelIndex& a,const QModelIndex& b){tableCells+=(b.row()-a.row()+1)*(b.column()-a.column()+1);for(int r=a.row();r<=b.row();++r)for(int c=a.column();c<=b.column();++c)touchedCells.insert({r,c});});
    QObject::connect(cells,&QAbstractItemModel::rowsInserted,&app,[&]{++tableInserted;});
    QObject::connect(cells,&QAbstractItemModel::rowsRemoved,&app,[&]{++tableRemoved;});
    QObject::connect(cells,&QAbstractItemModel::layoutChanged,&app,[&]{++tableLayouts;});
    QObject::connect(cells,&QAbstractItemModel::modelReset,&app,[&]{++tableResets;});
    // The ticket bar is told the stages of the table's rows; count what it is really sent.
    QWidget* bar=nullptr;for(auto* child:view.findChildren<QWidget*>())if(child->property("pgn_ticket_atlas_table_stages").isValid())bar=child;
    if(!bar){std::printf("FAIL the ticket bar was never given the table's stages\n");return 3;}
    const auto stagesSent=[&]{return bar->property("pgn_ticket_atlas_table_stages_sent").toInt();};
    const auto renders=[&]{const auto value=view.property("pgn_work_renders");return value.isValid()?value.toInt():-1;};
    auto* model=tree->model();
    int removed=0,inserted=0,changed=0,resets=0;
    QObject::connect(model,&QAbstractItemModel::rowsRemoved,&app,[&]{++removed;});
    QObject::connect(model,&QAbstractItemModel::rowsInserted,&app,[&]{++inserted;});
    QObject::connect(model,&QAbstractItemModel::dataChanged,&app,[&]{++changed;});
    QObject::connect(model,&QAbstractItemModel::modelReset,&app,[&]{++resets;});
    const auto settle=[&](int ms){QElapsedTimer t;t.start();while(t.elapsed()<ms){app.processEvents(QEventLoop::AllEvents,10);}};
    const auto rowOf=[&](int ticket){for(int r=0;r<table->rowCount();++r)if(table->item(r,0)->data(Qt::UserRole).toString()==hex(ticket))return r;return -1;};
    const auto auditParent=[&]()->QTreeWidgetItem*{for(int i=0;i<tree->topLevelItemCount();++i)if(tree->topLevelItem(i)->childCount())return tree->topLevelItem(i);return nullptr;};

    QJsonArray scenarios;
    const auto run=[&](const QString& key,int ticket,std::function<void()> newBlock,bool valuesMayChange,int cellsAllowed=0,int stagesAllowed=0){
        const int row=rowOf(ticket);if(row<0){need(false,key+": ticket on the page");return;}
        table->selectRow(row);settle(700);
        auto* parent=auditParent();if(parent)parent->setExpanded(true);
        tree->setCurrentItem(tree->topLevelItem(2));settle(50);
        tree->verticalScrollBar()->setValue(tree->verticalScrollBar()->maximum()/2);settle(50);
        QList<QTreeWidgetItem*> before;for(int i=0;i<tree->topLevelItemCount();++i)before.append(tree->topLevelItem(i));
        const int scroll=tree->verticalScrollBar()->value();const auto current=tree->currentItem();const auto texts=[&]{QStringList all;for(int i=0;i<tree->topLevelItemCount();++i)all<<tree->topLevelItem(i)->text(0)+"="+tree->topLevelItem(i)->text(1);return all;};
        const auto beforeTexts=texts();
        removed=inserted=changed=resets=0;
        QList<QTableWidgetItem*> tableItems;for(int r=0;r<table->rowCount();++r)for(int c=0;c<table->columnCount();++c)tableItems.append(table->item(r,c));
        tableCells=tableInserted=tableRemoved=tableLayouts=tableResets=0;touchedCells.clear();const int rendersBefore=renders(),sentBefore=stagesSent();
        QJsonArray frames;QList<QImage> pictures;int emptyFrames=0,lostIdentity=0,lostScroll=0,lostOpen=0,lostCurrent=0,tableUnselected=0;
        newBlock();refresh->click();
        QElapsedTimer clock;clock.start();
        while(clock.elapsed()<900){
            app.processEvents(QEventLoop::AllEvents,5);
            QJsonObject frame{{"ms",clock.elapsed()},{"rows",tree->topLevelItemCount()},{"removed",removed},{"inserted",inserted},{"changed",changed},{"resets",resets},
                              {"scroll",tree->verticalScrollBar()->value()}};
            bool same=tree->topLevelItemCount()==before.size();for(int i=0;same&&i<before.size();++i)same=tree->topLevelItem(i)==before[i];
            frame.insert("same items",same);
            if(!tree->topLevelItemCount())++emptyFrames;
            if(!same)++lostIdentity;
            if(tree->verticalScrollBar()->value()!=scroll)++lostScroll;
            auto* open=auditParent();if(parent&&(!open||!open->isExpanded()))++lostOpen;
            if(tree->currentItem()!=current||!current)++lostCurrent;
            if(table->selectionModel()->selectedRows().isEmpty())++tableUnselected;
            frames.append(frame);
            if(pictures.size()<48)pictures.append(tree->grab().toImage());
            QElapsedTimer pause;pause.start();while(pause.elapsed()<10)app.processEvents(QEventLoop::AllEvents,2);
        }
        // A strip of what the eye saw, one picture per 10 ms.
        if(!pictures.isEmpty()){
            const QSize one=pictures.first().size()/2;const int columns=8,rows=(pictures.size()+columns-1)/columns;
            QImage strip(QSize(one.width()*columns,(one.height()+16)*rows),QImage::Format_RGB32);strip.fill(QColor("#010b10"));QPainter p(&strip);p.setPen(QColor("#9fd8cf"));
            for(int i=0;i<pictures.size();++i){const QPoint at((i%columns)*one.width(),(i/columns)*(one.height()+16));
                p.drawImage(QRect(at+QPoint(0,16),one),pictures[i]);p.drawText(at+QPoint(4,12),QString("%1 ms · %2 rows").arg(frames[i].toObject().value("ms").toInteger()).arg(frames[i].toObject().value("rows").toInt()));}
            p.end();strip.save(folder.filePath(name+"-"+key+".png"));
        }
        const auto afterTexts=texts();
        int otherCells=0;{int at=0;for(int r=0;r<table->rowCount();++r)for(int c=0;c<table->columnCount();++c,++at)if(at>=tableItems.size()||table->item(r,c)!=tableItems[at])++otherCells;}
        const int rendered=rendersBefore<0?-1:renders()-rendersBefore,sent=stagesSent()-sentBefore;
        QJsonObject out{{"scenario",key},{"rows before",int(before.size())},{"rows after",tree->topLevelItemCount()},{"frames",frames.size()},
                        {"frames with an empty panel",emptyFrames},{"frames with other row objects",lostIdentity},{"frames with the scroll moved",lostScroll},
                        {"frames with the audit closed",lostOpen},{"frames with the chosen row lost",lostCurrent},{"frames with no row chosen in the table",tableUnselected},
                        {"rows removed",removed},{"rows inserted",inserted},{"values changed",changed},{"model resets",resets},
                        {"texts changed",beforeTexts!=afterTexts},{"timeline",frames},
                        {"table: renders",rendered},{"ticket bar: stages sent",sent},{"table: cells changed",int(touchedCells.size())},{"table: cell changes signalled",tableCells},{"table: rows inserted",tableInserted},{"table: rows removed",tableRemoved},
                        {"table: re-sorts (layout changed)",tableLayouts},{"table: model resets",tableResets},{"table: cells made again",otherCells}};
        scenarios.append(out);
        std::printf("%s: empty %d, other objects %d, scroll moved %d, audit closed %d, chosen lost %d, removed %d, inserted %d, changed %d\n",qPrintable(key),
                    emptyFrames,lostIdentity,lostScroll,lostOpen,lostCurrent,removed,inserted,changed);
        std::printf("   table: renders %d, bar stages sent %d, cells changed %d (%d signals), rows inserted %d, removed %d, re-sorts %d, resets %d, cells made again %d\n",
                    rendered,sent,int(touchedCells.size()),tableCells,tableInserted,tableRemoved,tableLayouts,tableResets,otherCells);
        if(check){
            need(emptyFrames==0,key+": the panel is never empty");
            need(lostIdentity==0&&removed==0&&inserted==0&&resets==0,key+": no row is torn down or made again");
            need(lostScroll==0,key+": the scroll stays");
            need(lostOpen==0,key+": an open audit stays open");
            need(lostCurrent==0,key+": the chosen row stays chosen");
            need(tableUnselected==0,key+": the table keeps its chosen ticket");
            need(tableInserted==0&&tableRemoved==0&&tableResets==0&&otherCells==0,key+": no table row or cell is made again");
            need(tableLayouts==0,key+": the table is not sorted again");
            need(touchedCells.size()<=cellsAllowed,key+QString(": at most %1 table cells change").arg(cellsAllowed));
            if(cellsAllowed==0)need(rendered==0,key+": nothing changed, the table is not drawn again");
            need(rendered<=1,key+": the table is drawn at most once");
            need(sent<=stagesAllowed,key+QString(": the ticket bar is sent its stages at most %1 time(s)").arg(stagesAllowed));
            if(!valuesMayChange)need(beforeTexts==afterTexts,key+": nothing to change, nothing changes");
            else need(beforeTexts!=afterTexts,key+": the new values are shown");
        }
    };
    // 1. The block changes nothing about this ticket; its evidence is on the page.
    run("1-tip-only-page",10,[&]{++height;tip=hex(height*7);rebuildPage();},false);
    // 2. Same, for a ticket whose evidence is read on its own.
    run("2-tip-only-read",20,[&]{++height;tip=hex(height*7);rebuildPage();},false);
    // 3. The block commits one of the ticket's audits: one value changes.
    run("3-audit-committed",30,[&]{++height;tip=hex(height*7);
        for(int i=0;i<audits.size();++i){auto audit=audits[i].toObject();if(audit.value("request_id")!=hex(30))continue;
            auto jobs=audit.value("jobs").toArray();auto job=jobs[0].toObject();job.insert("state","committed");jobs[0]=job;audit.insert("jobs",jobs);audits[i]=audit;}
        rebuildPage();},true,3,1);
    // 4. The path of cc4bee1a (21 Dec 2026): each page read gives its tip to the Wallet explorer, which reads the merits of
    // the new block and tells this tab, which draws its table again (rewardsRead). The panel must not notice.
    run("4-block-then-merits",40,[&]{++height;tip=hex(height*7);rebuildPage();
        QTimer::singleShot(80,&app,[&]{view.rewardsRead();});QTimer::singleShot(400,&app,[&]{view.rewardsRead();});},false);
    // 5. The new block pays a rosette to one ticket on the page: only its cells change.
    run("5-one-merit-changes",40,[&]{++height;tip=hex(height*7);rebuildPage();
        auto paid=merits.value("1050");paid.counts[1]+=1;paid.goldMerit=0.777;merits.insert("1050",paid);
        QTimer::singleShot(80,&app,[&]{view.rewardsRead();});},false,5);
    report.insert("name",name);report.insert("scenarios",scenarios);
    QFile file(folder.filePath(name+".json"));if(file.open(QIODevice::WriteOnly))file.write(QJsonDocument(report).toJson());
    std::printf("%s: %d failure(s)\n",qPrintable(name),failures);
    return failures?1:0;
}
