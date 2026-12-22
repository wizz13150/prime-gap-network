#pragma once
// Tab 02 at opening (Alex, 22 Dec 2026: "only the green rows, and no issue hour"). Until this node's own service answers,
// 30 s to 3 minutes, the page comes from the Core alone: settled tickets without their hour, and no ticket under way.
// The last page the service gave is kept on this computer. It gives back what cannot have changed, the hour a ticket was
// issued, and the tickets under way whose hour is not over. The chain keeps the last word: a ticket it settled is settled.
#include "wallet/public_work_merge.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>
#include <QThreadPool>
#include <atomic>
#include <memory>

namespace pgn::ui {
class RememberedWorkPage {
public:
    static constexpr int PageRows=100;
    static constexpr qint64 MostBytes=8*1024*1024;
    static constexpr qint64 EverySeconds=30;
    // beside: the file is written by another thread than the interface's. A write waits for the disk (flush, then rename):
    // on a loaded PC it held the whole window (Alex, 22 Dec 2026).
    explicit RememberedWorkPage(QString file,bool beside=false):file_(std::move(file)),beside_(beside){}

    // The first page, as the service gave it. Written at most every 30 s, and only when its tickets changed.
    bool keep(const QJsonObject& page,qint64 now){
        const auto leases=page.value("leases").toArray();
        if(leases.isEmpty()||page.value("genesis").toString().isEmpty()||(kept_>0&&now>=kept_&&now-kept_<EverySeconds)||leases==leases_)return false;
        if(beside_){
            // One write at a time: while the last one waits for the disk, this page is offered again at the next reading.
            if(writing_->exchange(true))return false;
            kept_=now;leases_=leases;
            QThreadPool::globalInstance()->start([file=file_,page,writing=writing_]{write(file,page);writing->store(false);});
            return true;
        }
        if(!write(file_,page))return false;
        kept_=now;leases_=leases;
        return true;
    }
    static bool write(const QString& path,const QJsonObject& page){
        const auto bytes=QJsonDocument(QJsonObject{{"schema","PGN_LAST_TICKET_PAGE_V1"},{"genesis",page.value("genesis")},{"leases",page.value("leases")},
            {"reports",page.value("reports")},{"audits",page.value("audits")}}).toJson(QJsonDocument::Compact);
        if(bytes.size()>MostBytes)return false;
        QDir().mkpath(QFileInfo(path).path());
        QSaveFile file(path);
        return file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size()&&file.commit();
    }
    // The page of the Core, completed. The page itself when nothing usable is kept.
    QJsonObject complete(QJsonObject page,qint64 now){
        using Source=pgn::wallet::PublicWorkSource;
        if(!read_){read_=true;QFile file(file_);if(file.size()>0&&file.size()<=MostBytes&&file.open(QIODevice::ReadOnly))last_=QJsonDocument::fromJson(file.readAll()).object();}
        const auto& last=last_;
        if(last.value("schema")!="PGN_LAST_TICKET_PAGE_V1"||last.value("genesis").toString().isEmpty()||last.value("genesis")!=page.value("genesis"))return page;
        const auto rows=[](const QJsonObject& from){return Source::rows({{"state",from},{"reports",from.value("reports")},{"audits",from.value("audits")}});};
        auto chain=rows(page);const auto known=rows(last);
        Source::addDates(chain,known);
        QHash<QString,QJsonObject> underWay;QSet<QString> onChain;
        for(const auto& row:known)if(Source::unsettled(row.lease))underWay.insert(ticketOf(row.lease),row.lease);
        for(auto& row:chain){
            onChain.insert(ticketOf(row.lease));
            // Under way at the last closing, settled since: the same ticket of the same miner keeps the hour signed for it.
            const auto before=underWay.value(ticketOf(row.lease));
            if(before.isEmpty()||Source::dated(row)||before.value("miner_script")!=row.lease.value("miner_script")||before.value("issued_time").toInteger()<=0)continue;
            for(const auto* key:{"issued_time","issued_time_source"})if(before.contains(QLatin1String(key)))row.lease.insert(QLatin1String(key),before.value(QLatin1String(key)));
        }
        QList<Source::Row> all;
        for(const auto& row:known){
            const auto issued=row.lease.value("issued_time").toInteger();
            if(!Source::unsettled(row.lease)||issued<=0||issued>now+60||issued+3600<=now||onChain.contains(ticketOf(row.lease)))continue;
            all.append(row);
        }
        const auto waiting=all.size();
        all+=chain;
        QJsonArray leases,reports,audits;
        for(const auto& row:all.mid(0,PageRows)){
            leases.append(row.lease);
            if(!row.report.isEmpty())reports.append(row.report);
            if(!row.audit.isEmpty())audits.append(row.audit);
        }
        page.insert("leases",leases);page.insert("reports",reports);page.insert("audits",audits);
        if(page.contains("active_lease_count"))page.insert("active_lease_count",page.value("active_lease_count").toInteger()+waiting);
        shown_=page;
        return page;
    }
    // A ticket under way put back on the page: the Core does not know it, its evidence is the one kept. Empty for any other.
    QJsonObject ticket(const QString& request)const{
        for(const auto& value:shown_.value("leases").toArray()){
            const auto lease=value.toObject();
            if(lease.value("request")!=request||!pgn::wallet::PublicWorkSource::unsettled(lease))continue;
            auto page=shown_;page.insert("leases",QJsonArray{lease});
            for(const auto* part:{"reports","audits"}){
                QJsonArray own;const auto key=QLatin1String(part);
                for(const auto& entry:shown_.value(key).toArray())if(entry.toObject().value("request_id")==request||entry.toObject().value("request")==request)own.append(entry);
                page.insert(key,own);
            }
            return page;
        }
        return {};
    }
private:
    static QString ticketOf(const QJsonObject& lease){return lease.value("ticket_number").toString();}
    QString file_;
    QJsonArray leases_;
    QJsonObject last_,shown_;
    bool read_{},beside_{};
    std::shared_ptr<std::atomic_bool> writing_{std::make_shared<std::atomic_bool>(false)};
    qint64 kept_{};
};
}
