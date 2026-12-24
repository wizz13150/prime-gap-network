// Tab 02: a ticket nobody has offers the closest ones that exist, and no date of the table is ever cut.
#include "ui/network_work_view.h"
#include "ui/panel_style.h"
#include <QDir>
#include <iostream>
#include <stdexcept>
using pgn::ui::NetworkWorkView;
using Integer=pgn::wallet::AtlasInteger;
namespace {
const Integer Origin("148000000000000000000"),Width("200000000000000"),Limit("39614081257132168796771975168");
int checks=0;void need(bool ok,const std::string& why){++checks;if(!ok)throw std::runtime_error(why);}
QString text(const Integer& v){return QString::fromStdString(v.str());}
QString id(int n){return QString::number(n,16).rightJustified(64,'0');}
QJsonObject lease(int n,const QString& miner){
    return {{"request",id(n)},{"ticket_number",QString::number(n)},{"start",text(Origin+(n-1)*Width)},{"end",text(Origin+n*Width)},{"miner_script",miner},{"issued",n},{"issued_time",1796528072+n*60},{"deadline_time",1796535272+n*60},{"deadline_clock","issuer_time"}};
}
// The answer of a node, as getpgnticketatlas builds it: every ticket in order, the first hundred in details.
QJsonObject atlas(const std::vector<int>& tickets,QString start,QString end,int bins){
    const Integer a=start.isEmpty()?Origin:Integer(start.toStdString()),b=end.isEmpty()?Limit:Integer(end.toStdString());
    const auto stages=[](const std::vector<Integer>& held){QJsonObject all;Integer sum{};for(const auto& h:held)sum+=h;
        for(const auto* s:pgn::wallet::AtlasStates){const bool on=QString(s)=="audits_passed";all.insert(s,QJsonObject{{"tickets",on?int(held.size()):0},{"positions",on?text(sum):QString("0")}});}return all;};
    QJsonArray details,parts;std::vector<Integer> held;
    for(const int n:tickets){const Integer s=Origin+(n-1)*Width,e=s+Width;if(e<=a||s>=b)continue;held.push_back(std::min(e,b)-std::max(s,a));
        if(details.size()<100)details.append(QJsonObject{{"request",id(n)},{"start",text(s)},{"end",text(e)},{"ticket_number",QString::number(n)},{"stage","audits_passed"},{"miner_script","0014"+QString(40,'e')}});}
    const Integer span=b-a;for(int i=0;i<bins;++i){const Integer x=a+span*i/bins,y=a+span*(i+1)/bins;std::vector<Integer> in;
        // The tickets are sorted: only those of this part are visited.
        const Integer first=(x-Origin)/Width+1;const int low=first>tickets.back()?tickets.back()+1:first.convert_to<int>();
        for(auto at=std::lower_bound(tickets.begin(),tickets.end(),low);at!=tickets.end();++at){const Integer s=Origin+(*at-1)*Width,e=s+Width;if(s>=y)break;if(e>x)in.push_back(std::min(e,y)-std::max(s,x));}
        parts.append(QJsonObject{{"start",text(x)},{"end",text(y)},{"stages",stages(in)}});}
    return {{"schema","PGN_TICKET_ATLAS_V1"},{"genesis",QString(64,'a')},{"bestblockhash",QString(64,'b')},{"height",150},{"range_origin",text(Origin)},{"range_limit",text(Limit)},{"ticket_width",text(Width)},
        {"start",text(a)},{"end",text(b)},{"tracked_assignments",int(tickets.size())},{"overlapping_assignments",0},{"visible_assignments",int(held.size())},{"current_assignments_complete",true},{"details_truncated",held.size()>100},{"details",details},{"totals",stages(held)},{"bins",parts}};
}
}
int main(int argc,char** argv){QApplication app(argc,argv);app.setStyleSheet(pgn::ui::dataPanelStyle());try{
    std::vector<int> settled;for(int n=1;n<=4000;++n)if(n%7!=3&&(n<900||n>940))settled.push_back(n);
    const QString address="tpgn1q0f72mhnxda6sm8tw96df3g90laap0d0spga63j",mine=pgn::social::segwitV0Script(address),other="0014"+QString(40,'d');
    QJsonArray leases;for(const int n:{4205,4100,4060,4031})leases.append(lease(n,n==4060?mine:other));
    QJsonObject page{{"leases",leases},{"reports",QJsonArray{}},{"audits",QJsonArray{}},{"genesis",QString(64,'a')},{"bestblockhash",QString(64,'b')},{"height",150},{"active_lease_count",4}};
    int asked=0;bool down=false;QList<std::function<void()>> late;bool hold=false;
    const auto reader=[&](const QString& a,const QString& b,int bins,std::function<void(QJsonObject,QString)> done){asked+=a.isEmpty()&&bins==1; // the first question of the offer; the map above asks in more parts
        const auto answer=[=,&settled,&down]{if(down)done({},"The node is away");else done(atlas(settled,a,b,bins),{});};if(hold)late.append(answer);else answer();};
    NetworkWorkView view([&](int,NetworkWorkView::Result done){done(page,{});},[](const QString&,NetworkWorkView::Result done){done({},"No detail");},nullptr,reader);
    view.setTicketNumberReader([&](const QString& number,NetworkWorkView::Result done,std::function<void(QJsonObject)>){
        QJsonObject none=page;QJsonArray rows;for(const auto& row:leases)if(row.toObject().value("ticket_number")==number)rows.append(row);none.insert("leases",rows);done(none,{});});
    view.resize(1366,800);view.show();
    auto* table=view.findChild<QTableWidget*>("pgn-network-ticket-table");auto* search=view.findChild<QLineEdit*>("pgn-work-ticket-search");auto* near=view.findChild<QWidget*>("pgn-work-nearest");
    const auto wait=[&](int ms=140){QElapsedTimer t;t.start();while(t.elapsed()<ms)app.processEvents(QEventLoop::AllEvents,10);};wait(400);
    need(table&&search&&near&&table->rowCount()==4,"the table and its search");
    const auto whole=[&]{for(int c=0;c<table->columnCount();++c){if(table->isColumnHidden(c))continue;for(int r=0;r<table->rowCount();++r)if(table->sizeHintForIndex(table->model()->index(r,c)).width()>table->columnWidth(c))return false;}return true;};
    for(const int width:{900,1366,1920,2560}){view.resize(width,800);wait(60);need(whole(),"a value of the table is cut at "+std::to_string(width));
        if(argc>1)view.grab().save(QString("%1/onglet02-%2.png").arg(argv[1]).arg(width));}
    view.resize(1366,800);wait(60);
    need(!near->isVisible()&&!asked,"nothing is offered while the list is shown");
    const auto offered=[&]{QStringList all;for(int i=0;i<4;++i)if(auto* chip=near->findChild<QPushButton*>(QString("pgn-work-nearest-%1").arg(i));near->isVisible()&&chip->isVisible())all.append(chip->property("pgn_ticket").toString());return all.join(' ');};
    const auto look=[&](const QString& number){search->setText(number);wait(400);return offered();};
    const auto expect=[&](const QString& got,const char* wanted,const std::string& why){need(got==wanted,why+got.toStdString());};
    expect(look("920"),"897 898 942 943","around a hole of the chain: ");
    if(argc>1)view.grab().save(QString("%1/ticket-absent.png").arg(argv[1]));
    expect(look("4050"),"3999 4031 4060 4100","the running tickets of the page count too: ");
    expect(look("99999"),"4100 4205","past the last ticket: ");
    expect(look("3"),"1 2 4 5","before the first hole: ");
    {const auto text=near->findChild<QPushButton*>("pgn-work-nearest-2")->text();need(text.contains("Ticket 4"),"the button names its ticket");}
    // A click opens the ticket, and the offer leaves with it.
    look("4050");near->findChild<QPushButton*>("pgn-work-nearest-2")->click();wait();
    need(search->text()=="4060"&&table->rowCount()==1&&!near->isVisible(),"a click opens the ticket offered");
    search->clear();wait();need(table->rowCount()==4&&!near->isVisible(),"the list comes back whole");
    // The same question is not asked again while nothing changed; a late answer to an older question is dropped.
    look("920");const int before=asked;for(auto* b:view.findChildren<QPushButton*>())if(b->text()=="Refresh")b->click();wait();
    need(offered()=="897 898 942 943","a refresh keeps the offer");need(asked==before,"a refresh without news asks the chain again");
    hold=true;search->setText("3");wait();search->clear();wait();hold=false;for(const auto& go:std::exchange(late,{}))go();wait();need(!near->isVisible(),"a late answer opens an offer nobody waits for");
    // The chain cannot answer: the tickets of the page are still offered, and nothing is invented.
    down=true;expect(look("4070"),"4031 4060 4100 4205","without the chain, the page alone: ");down=false;
    // My tickets: only mine are offered.
    search->clear();wait();view.setMiningIdentity(QString(64,QLatin1Char(97)),address);view.findChild<QPushButton*>("pgn-work-scope-mine")->click();wait();
    expect(look("4070"),"4060","only my own tickets: ");
    if(argc>1)view.grab().save(QString("%1/ticket-absent-a-moi.png").arg(argv[1]));
    std::cout<<"PASS nearest tickets and whole dates: "<<checks<<" checks\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL after "<<checks<<" checks: "<<e.what()<<"\n";return 1;}}
