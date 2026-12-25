// Real widget callbacks, no display, Core or wallet. No recorded private data.
#include <pgn/ticket_atlas_projection.h>
#define main pager_fixture_main
#include "network_work_pager_test.cpp"
#undef main

using namespace pgn::core;

QJsonObject atlasAnswer(const TicketAtlasProjection& p,int height) {
    QJsonObject stages;
    for(const auto* state:pgn::wallet::AtlasStates) {
        const bool passed=QString(state)=="audits_passed";
        stages[state]=QJsonObject{{"tickets",passed?258:0},{"positions",passed?"2580":"0"}};
    }
    QJsonArray rows;
    for(int i=0;i<100;++i)
        rows.append(QJsonObject{{"request",Ledger::id(i)},{"ticket_number",QString::number(i+1)},
          {"miner_script","aa"},{"stage","audits_passed"},{"start",QString::number(1000+i*10)},
          {"end",QString::number(1010+i*10)}});
    return {{"schema","PGN_TICKET_ATLAS_V1"},{"genesis",QString(64,'a')},{"bestblockhash",Ledger::id(height)},
        {"height",height},{"range_origin","1000"},{"range_limit","3580"},{"ticket_width","10"},
        {"current_assignments_complete",true},{"start","1000"},{"end","3580"},
        {"overlapping_assignments",int(p.OverlappingAssignments())},{"tracked_assignments",int(p.AllAssignments())},
        {"details_truncated",true},{"details",rows},{"visible_assignments",258},{"totals",stages},
        {"bins",QJsonArray{QJsonObject{{"start","1000"},{"end","3580"},{"stages",stages}}}}};
}

int main(int argc,char** argv){
    QApplication app(argc,argv);
    QTemporaryDir settings;
    if(!settings.isValid()){
        std::cerr<<"Cannot create atlas probe settings directory\n";
        return 2;
    }
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,settings.path());
    TicketAtlasProjection p(1000,3580,16),old(1000,3580,16);
    bool refused=false;
    for(int i=0;i<258;i++){
        int copies=(i==8||i==201)?2:1;
        for(int j=0;j<copies;j++){
            auto a=1000+10*i;
            if(!refused) try {old.Add(a,a+10,AtlasStage::Passed);}
            catch(const std::invalid_argument&){refused=true;}
            p.AddCovered(a,a+10,AtlasStage::Passed);
        }
    }
    int phase=0;
    pgn::ui::TicketAtlasView atlas([&](auto,auto,int,auto done){
        if(phase==1)done({},"Invalid ordered atlas assignment");
        else done(atlasAnswer(p,318+phase),{});
    });
    const auto snapshot=[&]{return atlas.property("pgn_ticket_atlas_snapshot").toJsonObject();};
    atlas.prepareStartup();
    auto start=snapshot();
    phase=1;
    atlas.prepareStartup();
    QString alert=atlas.property("pgn_ticket_atlas_error").toString();
    QString stale;
    for(auto *label:atlas.findChildren<QLabel*>())
        if(label->text().contains("Atlas unavailable"))stale+=label->text();
    auto kept=snapshot();
    phase=2;
    atlas.prepareStartup();
    auto end=snapshot();
    QString current;
    for(auto *label:atlas.findChildren<QLabel*>())
        if(label->text().contains("tickets in view"))current+=label->text();
    auto oldWire=end;
    oldWire.remove("overlapping_assignments");
    const auto validate=[](const QJsonObject& row){
        return pgn::wallet::validateTicketAtlas(row,row.value("genesis").toString(),{}, {}, 1);
    };
    const bool legacyAccepted=validate(oldWire).isEmpty();
    oldWire.insert("overlapping_assignments",-1);
    const bool invalidRejected=!validate(oldWire).isEmpty();
    QJsonObject out{{"refused",refused},{"tracked",int(p.AllAssignments())},
      {"current",current},{"legacy",legacyAccepted},{"invalidRejected",invalidRejected},
      {"overlaps",int(p.OverlappingAssignments())},
      {"positions",int(p.Totals()[size_t(AtlasStage::Passed)].positions)},
      {"before",start.value("height")},{"retained",kept==start},{"alert",alert},
      {"warning",stale},{"after",end.value("height")},{"reset",atlas.property("pgn_ticket_atlas_error").toString()}};

    Ledger ledger{115};
    auto page=ledger.snapshot({0});
    auto stalePage=page;
    int lookups=0;
    auto revise=[](QJsonObject page, QChar owner,QChar root,QChar tip) {
        auto lease=page["leases"].toArray().first().toObject();
        auto report=page["reports"].toArray().first().toObject();
        lease["miner_script"]=QString(40,owner);
        report["miner_script"]=QString(40,owner);
        report["report_root"]=QString(64,root);
        lease["report_root"]=QString(64,root);
        report["block"]=QString(64,tip);
        page["bestblockhash"]=QString(64,tip);
        page["leases"]=QJsonArray{lease};
        page["reports"]=QJsonArray{report};
        return page;
    };
    page=revise(page,'a','c','b');
    NetworkWorkView view([&](int,auto done){done(page,{});},[&](const QString&,auto done){
        ++lookups;done(stalePage,{});
    });
    view.setTicketNumberReader([&](const QString&,auto done,auto){done(page,{});});
    view.setAttribute(Qt::WA_DontShowOnScreen);
    view.resize(1200,800); view.show();Screen::settle();
    auto* field=view.findChild<QLineEdit*>("pgn-work-ticket-search");
    auto* table=view.findChild<QTableWidget*>("pgn-network-ticket-table");
    if(!field||!table||table->rowCount()!=1){
        std::cerr<<"Ticket 115 fixture did not show one row (rows="
                 <<(table?table->rowCount():-1)<<", search="<<bool(field)<<")\n";
        return 2;
    }
    auto refresh=[&]{
        for(auto* b:view.findChildren<QPushButton*>())if(b->text()=="Refresh")b->click();
        Screen::settle();
    };
    auto evidence=[&]{return view.property("pgn_selected_ticket_evidence").toJsonObject();};
    field->setText("115");table->selectRow(0);Screen::settle();
    out["initial"]=evidence().value("bestblockhash");
    stalePage=page;
    auto changed=revise(page,'d','f','e');
    page=changed;page["reports"]=stalePage.value("reports");
    refresh();
    field->clear();field->setText("115");table->selectRow(0);Screen::settle();
    out["clear"]=evidence().isEmpty();out["lookups"]=lookups;
    page=changed;
    refresh();field->clear();field->setText("115");table->selectRow(0);Screen::settle();
    out["restored"]=evidence().value("reports").toArray().first().toObject().value("report_root");
    std::cout<<QJsonDocument(out).toJson(QJsonDocument::Compact).toStdString()<<std::endl;
}
