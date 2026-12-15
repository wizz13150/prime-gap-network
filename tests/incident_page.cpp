// Real multi-peer reader, using only the two loopback doubles of the native test.
#define main all_nodes_test_main
#include "work_view_all_nodes_test.cpp"
#undef main
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);
    QFile pem(app.arguments().at(2));
    if(!pem.open(QIODevice::ReadOnly)) return 3;
    auto cert=QSslCertificate::fromPath(app.arguments().at(1)).value(0);
    auto tls=QSslConfiguration::defaultConfiguration();
    tls.setLocalCertificate(cert);
    tls.setPrivateKey(QSslKey(&pem,QSsl::Ec));
    tls.setPeerVerifyMode(QSslSocket::VerifyNone);
    Node a(tls),b(tls);
    // Two intervening identifiers are synthetic. Duplicate copies of a
    // pending row and of settled history must appear exactly once.
    auto add=[](Node& n,int ticket,int seconds){
        auto row=pendingRow(1,ticket,1796556410+seconds);
        row.lease["ticket_number"]=QString::number(ticket);
        n.rows.append(row);
    };
    add(a,115,780);add(b,287,520);add(a,275,260);add(b,53,0);add(a,53,0);
    for(int i=1200;i>1000;--i){a.rows.append(confirmedRow(i)); b.rows.append(confirmedRow(i));}
    Horizon h({a.origin(),b.origin()},cert);
    QString error;
    auto first=h.read(0,{},error);
    if(!error.isEmpty()){std::cerr<<error.toStdString();return 5;}
    auto delta=a.pages+b.pages;
    auto tickets=first.value("leases").toArray();
    auto table=h.all();
    QJsonArray initial;
    for(int i=0;i<4&&i<tickets.size();++i)
        initial.append(tickets[i].toObject().value("ticket_number"));
    auto idset=ids(table.rows);
    QJsonObject out{{"initial",initial},{"fetches",delta},{"total",table.rows.size()},
        {"bound",table.bound},{"all",idset==expected({&a,&b})}};
    Node firstNode(tls),secondNode(tls);
    for(int i=0;i<230;++i) firstNode.rows.append(pendingRow(2,i,7000-i));
    for(int i=0;i<150;++i) secondNode.rows.append(pendingRow(3,i,9000-i));
    Horizon cold({firstNode.origin(),secondNode.origin()},cert);
    auto newest=cold.read(0,{},error);
    if(!error.isEmpty()){std::cerr<<error.toStdString();return 6;}
    out["cold_rows"]=newest.value("leases").toArray().size();
    out["cold_first"]=newest.value("leases").toArray().first().toObject().value("ticket_number");
    out["cold_reads"]=firstNode.pages+secondNode.pages;
    out["cold_exact"]=newest.contains("active_lease_count");
    out["cold_minimum"]=newest.value("ticket_count_minimum");
    const auto navigation=cold.all();
    out["cold_total"]=navigation.total;
    out["cold_bound"]=navigation.bound;
    out["cold_all"]=navigation.error.isEmpty()&&navigation.rows.size()==navigation.total&&
                    ids(navigation.rows)==expected({&firstNode,&secondNode});
    std::cout<<QJsonDocument(out).toJson(QJsonDocument::Compact).toStdString()<<std::endl;
}
