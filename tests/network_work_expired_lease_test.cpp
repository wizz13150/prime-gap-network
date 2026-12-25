#include "ui/network_work_view.h"
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <iostream>

using pgn::ui::NetworkWorkView;

int main(int argc, char **argv)
{
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc, argv);
    QTemporaryDir settings;
    if (!settings.isValid()) return 6;
    app.setOrganizationName("Isolated");
    app.setApplicationName("NetworkWorkExpiredLease");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings.path());
    const auto id = QString(64, 'c');
    const auto head = QString(64, 'b');
    const auto genesis = QString(64, 'a');
    const QJsonObject ticket{{"request",id},{"ticket_number","14"},
        {"start","150000000000000000000"},{"end","150000250000000000000"},
        {"state","reported"},{"report_root",QString(64,'d')}};
    const QJsonObject report{{"request_id",id},{"report_root",QString(64,'d')},
        {"block",QString(64,'e')},{"height",45}};
    QJsonObject page{{"leases",QJsonArray{ticket}},{"reports",QJsonArray{}},
        {"audits",QJsonArray{}},{"bestblockhash",head},{"genesis",genesis},
        {"height",49},{"active_lease_count",1}};
    auto detail = page;
    detail.insert("leases",QJsonArray{});
    detail.insert("reports",QJsonArray{report});
    int reads = 0;
    NetworkWorkView view([&](int, NetworkWorkView::Result complete){complete(page,{});},
        [&](const QString& wanted, NetworkWorkView::Result complete){
            if(wanted==id)++reads;
            complete(detail,{});
        });
    view.resize(1200,850);
    view.show();
    // Read through the production action; opening queues a separate refresh.
    auto *refresh=view.findChild<QPushButton *>("pgn-work-refresh");
    if(!refresh)return 3;
    refresh->click();
    app.processEvents();
    auto *table = view.findChild<QTableWidget *>("pgn-network-ticket-table");
    auto *tree = view.findChild<QTreeWidget *>();
    if(!table||!tree||table->rowCount()!=1)return 1;
    table->setCurrentCell(0,0);
    table->selectRow(0);
    app.processEvents();
    const auto field = [tree](const QString& label) {
        for(int i=0;i<tree->topLevelItemCount();++i){
            const auto *item=tree->topLevelItem(i);
            if(item->text(0)!=label)continue;
            if(label=="Immutable report root"){
                // Verify both the stored digest and the text the user sees.
                const auto raw=item->data(1,Qt::UserRole).toString();
                if(item->text(1).remove(QChar(0x200B))!=raw || item->toolTip(1)!=raw)return QString{};
                return raw;
            }
            return item->text(1);
        }
        return QString{};
    };
    if(reads<1||field("Lease")!="Ticket no longer leased"||field("Immutable report root")!=QString(64,'d')
       ||!field("Positions").isEmpty())return 2;
    auto malformed=ticket;
    malformed.insert("start",QString());
    page.insert("leases",QJsonArray{malformed});
    page.insert("bestblockhash",QString(64,'f'));
    detail=page;
    detail.insert("reports",QJsonArray{report});
    refresh->click();
    app.processEvents();
    if(table->rowCount()!=1||field("Owned interval")!="Unavailable"||!field("Positions").isEmpty())return 4;
    page.insert("leases",QJsonArray{ticket});
    page.insert("bestblockhash",QString(64,'9'));
    detail=page;
    detail.insert("reports",QJsonArray{report});
    refresh->click();
    app.processEvents();
    if(table->rowCount()!=1||field("Positions").isEmpty()||field("Immutable report root")!=QString(64,'d'))return 5;
    std::cout << "Network Work: expired lease, unavailable interval, restored valid evidence\n";
    return 0;
}

