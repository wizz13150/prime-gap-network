#pragma once
// Tab 02 at opening (Alex, 22 Dec 2026: "only the green rows, and no issue hour"). Until this node's own service answers,
// 30 s to 3 minutes, the page comes from the Core alone: settled tickets without their hour, and no ticket under way.
// The last page the service gave is kept on this computer. It gives back what cannot have changed, the hour a ticket was
// issued, and the tickets under way whose hour is not over. The chain keeps the last word: a ticket it settled is settled.
#include "wallet/public_work_merge.h"
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>
#include <QThread>
#include <QThreadPool>
#include <atomic>
#include <functional>
#include <memory>

namespace pgn::ui {
class RememberedWorkPage:public std::enable_shared_from_this<RememberedWorkPage> {
public:
    static constexpr int PageRows=100;
    static constexpr qint64 MostBytes=8*1024*1024;
    static constexpr qint64 EverySeconds=30;
    // beside: the file is written by another thread than the interface's. A write waits for the disk (flush, then rename):
    // on a loaded PC it held the whole window (Alex, 22 Dec 2026).
    explicit RememberedWorkPage(QString file,bool beside=false):file_(std::move(file)),beside_(beside){}

    // The first page, as the service gave it. Written at most every 30 s, and only when what it shows changed: a ticket, one of
    // its audits, the count of the network. The last page given is kept in hand: flush() writes it when Horizon closes.
    bool keep(const QJsonObject& page,qint64 now){
        // A write beside the interface that failed: the page is offered again at this reading, not half a minute later.
        if(failed_->exchange(false)){kept_=0;face_={};}
        const auto leases=page.value("leases").toArray();
        if(leases.isEmpty()||page.value("genesis").toString().isEmpty())return false;
        offered_=page;offeredAt_=now;
        if((kept_>0&&now>=kept_&&now-kept_<EverySeconds)||faceOf(page)==face_)return false;
        if(beside_){
            // One write at a time: while the last one waits for the disk, this page is offered again at the next reading.
            if(writing_->exchange(true))return false;
            kept_=now;face_=faceOf(page);
            QThreadPool::globalInstance()->start([file=file_,page,now,writing=writing_,failed=failed_]{if(!write(file,page,now))failed->store(true);writing->store(false);});
            return true;
        }
        if(!write(file_,page,now))return false;
        kept_=now;face_=faceOf(page);
        return true;
    }
    // Horizon closes: the next opening shows this very page, not one half a minute older (Alex, 24 Dec 2026). The window is
    // gone, so this one write is done here; a write already under way is given two seconds.
    bool flush(){
        if(offered_.isEmpty()||(faceOf(offered_)==face_&&!failed_->load()))return false;
        QElapsedTimer waited;waited.start();
        while(writing_->load()&&waited.elapsed()<2000)QThread::msleep(5);
        if(writing_->load()||!write(file_,offered_,offeredAt_))return false;
        face_=faceOf(offered_);kept_=offeredAt_;failed_->store(false);
        return true;
    }
    static bool write(const QString& path,const QJsonObject& page,qint64 now=0){
        QJsonObject kept{{"schema","PGN_LAST_TICKET_PAGE_V2"},{"genesis",page.value("genesis")},{"leases",page.value("leases")},
            {"reports",page.value("reports")},{"audits",page.value("audits")}};
        addCoverage(kept,page);
        // How many tickets the network had, and when the node said it.
        for(const auto* key:{"active_lease_count","ticket_count_minimum"})if(page.contains(QLatin1String(key)))kept.insert(QLatin1String(key),page.value(QLatin1String(key)));
        if(now>0)kept.insert("seen_at",now);
        const auto bytes=QJsonDocument(kept).toJson(QJsonDocument::Compact);
        if(bytes.size()>MostBytes)return false;
        QDir().mkpath(QFileInfo(path).path());
        QSaveFile file(path);
        return file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size()&&file.commit();
    }
    // The band above the tickets, with the block it was read at: all of it, or none.
    static void addCoverage(QJsonObject& to,const QJsonObject& from){
        for(const auto* key:{"bestblockhash","height","scientific_coverage"})if(!from.contains(QLatin1String(key)))return;
        for(const auto* key:{"bestblockhash","height","scientific_coverage"})to.insert(QLatin1String(key),from.value(QLatin1String(key)));
    }
    static QJsonObject readKept(const QString& path){
        QFile file(path);
        return file.size()>0&&file.size()<=MostBytes&&file.open(QIODevice::ReadOnly)?renumbered(QJsonDocument::fromJson(file.readAll()).object()):QJsonObject{};
    }
    // A page kept before 23 Dec 2026: the search of 551f12d3 went back to 1.48e20 and ticket 1 is there now, so its
    // tickets stand 8,000 numbers higher (RewardStore::MovedTickets). Its band counted from the old first ticket.
    static QJsonObject renumbered(QJsonObject page){
        if(page.value("schema")!="PGN_LAST_TICKET_PAGE_V1")return page;
        page.insert("schema","PGN_LAST_TICKET_PAGE_V2");
        if(!page.value("genesis").toString().startsWith("551f12d3bf09cd5a"))return page;
        auto leases=page.value("leases").toArray();
        for(auto&& entry:leases){auto lease=entry.toObject();const auto number=lease.value("ticket_number").toString().toLongLong();
            if(number>0){lease.insert("ticket_number",QString::number(number+8000));entry=lease;}}
        page.insert("leases",leases);page.remove("scientific_coverage");
        return page;
    }
    // then() runs on the interface's thread once the kept file is read. A page written beside the interface and held by
    // a shared pointer reads it beside the interface too, once; any other runs then() at once and complete() reads it.
    void whenRead(std::function<void()> then){
        const auto self=weak_from_this().lock();auto* app=QCoreApplication::instance();
        if(read_||!beside_||!self||!app){then();return;}
        pending_.append(std::move(then));if(pending_.size()>1)return;
        QThreadPool::globalInstance()->start([self,app,file=file_]{
            const auto last=readKept(file);
            QMetaObject::invokeMethod(app,[self,last]{
                if(!self->read_){self->read_=true;self->last_=last;}
                const auto pending=self->pending_;self->pending_.clear();
                for(const auto& then:pending)then();
            },Qt::QueuedConnection);});
    }
    // The kept page alone, before the node answered anything (Alex, 23 Dec 2026: an empty table for three minutes). A ticket
    // whose hour ended since is left out: nobody here knows yet what became of it. Empty when nothing usable is kept.
    QJsonObject alone(const QString& genesis,qint64 now){
        if(!read_){read_=true;last_=readKept(file_);}
        if(last_.value("schema")!="PGN_LAST_TICKET_PAGE_V2"||genesis.isEmpty()||last_.value("genesis")!=genesis)return {};
        using Source=pgn::wallet::PublicWorkSource;
        QJsonArray leases,reports,audits;
        for(const auto& row:Source::rows({{"state",last_},{"reports",last_.value("reports")},{"audits",last_.value("audits")}})){
            const auto issued=row.lease.value("issued_time").toInteger();
            if(Source::unsettled(row.lease)&&(issued<=0||issued>now+60||issued+pgn::wallet::reservedSeconds(issued)<=now))continue;
            leases.append(row.lease);
            if(!row.report.isEmpty())reports.append(row.report);
            if(!row.audit.isEmpty())audits.append(row.audit);
        }
        if(leases.isEmpty())return {};
        shown_=QJsonObject{{"genesis",genesis},{"leases",leases},{"reports",reports},{"audits",audits}};
        addCoverage(shown_,last_);
        for(const auto* key:{"active_lease_count","ticket_count_minimum","seen_at"})if(last_.contains(QLatin1String(key)))shown_.insert(QLatin1String(key),last_.value(QLatin1String(key)));
        return shown_;
    }
    // The page of the Core, completed. The page itself when nothing usable is kept.
    QJsonObject complete(QJsonObject page,qint64 now){
        using Source=pgn::wallet::PublicWorkSource;
        if(!read_){read_=true;last_=readKept(file_);}
        const auto& last=last_;
        if(last.value("schema")!="PGN_LAST_TICKET_PAGE_V2"||last.value("genesis").toString().isEmpty()||last.value("genesis")!=page.value("genesis"))return page;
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
            if(!Source::unsettled(row.lease)||issued<=0||issued>now+60||issued+pgn::wallet::reservedSeconds(issued)<=now||onChain.contains(ticketOf(row.lease)))continue;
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
    static QJsonArray faceOf(const QJsonObject& page){return {page.value("leases"),page.value("reports"),page.value("audits"),page.value("active_lease_count"),page.value("ticket_count_minimum")};}
    QString file_;
    QJsonArray face_;
    QJsonObject offered_;
    qint64 offeredAt_{};
    QJsonObject last_,shown_;
    bool read_{},beside_{};
    QList<std::function<void()>> pending_;
    std::shared_ptr<std::atomic_bool> failed_{std::make_shared<std::atomic_bool>(false)};
    std::shared_ptr<std::atomic_bool> writing_{std::make_shared<std::atomic_bool>(false)};
    qint64 kept_{};
};
}
