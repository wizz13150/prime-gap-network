#pragma once
#include "ui/block_rewards.h"
#include <QDataStream>
#include <QDir>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <QVariant>
#include <map>

namespace pgn::ui::rewards {
// What the explorer read from the chain, kept on disk (Alex 20 Dec 2026: the same speed after three years of blocks).
// As every block index does (Bitcoin Core's indexes, electrs, mempool): one transaction per block, the last block read
// with its hash, and the reading goes on from there. The chain stays the only authority: a hash that is no longer in the
// chain, another genesis, another format or a damaged file empties the store and everything is read again.
class RewardStore {
public:
    static constexpr int Format=2;
    // What the Rewards table lists: every award, or those of one miner or one ticket.
    struct Filter { QString owner,ticket; };
    struct Totals { qint64 gold{},rosette{},audit{};qint64 golds{},rosettes{},audits{}; qint64 rows()const{return golds+rosettes+audits;} };
    struct Loaded { int height{};QString hash;QByteArray ledger;QHash<int,qint64> targets;std::map<int,BlockRewards> blocks;ReportBook book; };
    RewardStore()=default;
    ~RewardStore(){close();}
    RewardStore(const RewardStore&)=delete;RewardStore& operator=(const RewardStore&)=delete;
    bool ready()const{return open_;}
    bool open(const QString& directory,const QString& genesis,const QByteArray& policy){
        close();if(directory.isEmpty()||genesis.size()!=64||!QDir().mkpath(directory))return false;
        path_=QDir(directory).filePath(genesis.left(16)+"-rewards.sqlite");identity_=genesis+":"+QString::number(Format)+":"+QString::fromLatin1(policy.toHex());
        if(attach())return true;
        // Damaged or of another chain or format: it only repeats the chain, so it starts again empty.
        close();for(const auto* end:{"","-wal","-shm"})QFile::remove(path_+QString::fromLatin1(end));
        return attach();
    }
    void close(){if(name_.isEmpty())return;open_=false;{auto db=QSqlDatabase::database(name_,false);db.close();}QSqlDatabase::removeDatabase(name_);name_.clear();}
    void clear(){if(!open_)return;auto db=QSqlDatabase::database(name_);db.transaction();QSqlQuery q(db);
        for(const auto* table:{"block","report","award","total"})q.exec(QString("DELETE FROM %1").arg(QString::fromLatin1(table)));q.exec("DELETE FROM meta WHERE key<>'identity'");if(!db.commit())db.rollback();}
    // The reports and the block are written together, so that the store never holds one without the other.
    bool add(const BlockRewards& block,qint64 target,const QByteArray& ledger,const QVector<Report>& reports){
        if(!open_)return false;auto db=QSqlDatabase::database(name_);if(!db.transaction())return false;
        const bool kept=writeReports(db,reports)&&[&]{QSqlQuery q(db);q.prepare("INSERT OR REPLACE INTO block(height,hash,time,target,gold,explained,problem,awards) VALUES(?,?,?,?,?,?,?,?)");
            q.addBindValue(block.height);q.addBindValue(block.hash);q.addBindValue(block.time);q.addBindValue(target);q.addBindValue(block.gold);q.addBindValue(block.explained);q.addBindValue(block.problem);q.addBindValue(packAwards(block.awards));return q.exec();}()
            &&writeAwards(db,block)&&setMeta(db,"ledger",ledger);
        if(kept&&db.commit())return true;db.rollback();return false;
    }
    bool addReports(const QVector<Report>& reports){if(!open_||reports.isEmpty())return open_;auto db=QSqlDatabase::database(name_);if(!db.transaction())return false;if(writeReports(db,reports)&&db.commit())return true;db.rollback();return false;}
    // The answers below cost what they show, never the length of the chain.
    QVector<Award> page(const Filter& filter,qint64 offset,int limit)const{
        QVector<Award> out;if(!open_)return out;QSqlQuery q(QSqlDatabase::database(name_));q.setForwardOnly(true);
        q.prepare("SELECT "+columns()+" FROM award"+where(filter)+" ORDER BY height DESC,position LIMIT ? OFFSET ?");bind(q,filter);q.addBindValue(limit);q.addBindValue(offset);
        if(q.exec())while(q.next())out.append(award(q));return out;
    }
    Totals totals(const Filter& filter={})const{
        Totals t;if(!open_)return t;QSqlQuery q(QSqlDatabase::database(name_));const bool all=filter.owner.isEmpty()&&filter.ticket.isEmpty();
        q.prepare(all?QString("SELECT kind,rows,coin FROM total"):"SELECT kind,COUNT(*),SUM(coin) FROM award"+where(filter)+" GROUP BY kind");if(!all)bind(q,filter);
        if(q.exec())while(q.next()){const auto kind=Kind(q.value(0).toInt());const auto rows=q.value(1).toLongLong(),coin=q.value(2).toLongLong();
            if(kind==Kind::Gold||kind==Kind::Quadrigantium){t.golds+=rows;t.gold+=coin;}else if(kind==Kind::Audit){t.audits+=rows;t.audit+=coin;}else{t.rosettes+=rows;t.rosette+=coin;}}
        return t;
    }
    // Gold, Silver, Bronze and Rust paid to one ticket, and the best merit of its Golds (below zero when it has none).
    struct Ticket { QList<int> counts{0,0,0,0};double goldMerit{-1}; };
    Ticket ticket(const QString& number)const{
        Ticket t;if(!open_||number.isEmpty())return t;QSqlQuery q(QSqlDatabase::database(name_));q.prepare("SELECT kind,COUNT(*),MAX(merit) FROM award WHERE ticket_number=? GROUP BY kind");q.addBindValue(number);
        if(q.exec())while(q.next()){const auto kind=Kind(q.value(0).toInt());const int n=q.value(1).toInt();
            if(kind==Kind::Gold||kind==Kind::Quadrigantium){t.counts[0]+=n;if(!q.value(2).isNull())t.goldMerit=std::max(t.goldMerit,q.value(2).toDouble());}
            else if(kind==Kind::Silver)t.counts[1]+=n;else if(kind==Kind::Bronze)t.counts[2]+=n;else if(kind==Kind::Rust)t.counts[3]+=n;}
        return t;
    }
    // The newest Golds, oldest first.
    QVector<Award> lastGolds(int limit)const{
        QVector<Award> out;if(!open_)return out;QSqlQuery q(QSqlDatabase::database(name_));q.setForwardOnly(true);q.prepare("SELECT "+columns()+" FROM award WHERE kind<=1 ORDER BY height DESC LIMIT ?");q.addBindValue(limit);
        if(q.exec())while(q.next())out.prepend(award(q));return out;
    }
    // Nothing is returned unless the blocks follow each other from 1 to the last one, with its ledger.
    std::optional<Loaded> load()const{
        if(!open_)return {};auto db=QSqlDatabase::database(name_);Loaded out;QSqlQuery q(db);q.setForwardOnly(true);
        if(!q.exec("SELECT height,hash,time,target,gold,explained,problem,awards FROM block ORDER BY height"))return {};
        while(q.next()){BlockRewards b;b.height=q.value(0).toInt();b.hash=q.value(1).toString();b.time=q.value(2).toLongLong();b.gold=q.value(4).toBool();b.explained=q.value(5).toBool();b.problem=q.value(6).toString();
            if(b.height!=out.height+1||!unpackAwards(q.value(7).toByteArray(),b))return {};
            out.height=b.height;out.hash=b.hash;out.targets.insert(b.height,q.value(3).toLongLong());out.blocks.emplace_hint(out.blocks.end(),b.height,std::move(b));}
        if(out.height<1||!q.exec("SELECT value FROM meta WHERE key='ledger'")||!q.next())return {};
        out.ledger=q.value(0).toByteArray();
        if(!q.exec("SELECT request,ticket_request,ticket_number,owner,ticket,details_root,start,end,height,target_height FROM report"))return {};
        while(q.next()){Report r;r.request=q.value(0).toString();r.ticketRequest=q.value(1).toString();r.ticketNumber=q.value(2).toString();r.owner=q.value(3).toString();r.ticket=q.value(4).toString();r.detailsRoot=q.value(5).toString();
            r.start=q.value(6).toString();r.end=q.value(7).toString();r.height=q.value(8).toInt();r.targetHeight=q.value(9).toInt();out.book.add(r);}
        return out;
    }
private:
    static bool setMeta(QSqlDatabase& db,const QString& key,const QVariant& value){QSqlQuery q(db);q.prepare("INSERT OR REPLACE INTO meta(key,value) VALUES(?,?)");q.addBindValue(key);q.addBindValue(value);return q.exec();}
    static bool writeReports(QSqlDatabase& db,const QVector<Report>& reports){
        if(reports.isEmpty())return true;
        QSqlQuery q(db);q.prepare("INSERT OR REPLACE INTO report(request,ticket_request,ticket_number,owner,ticket,details_root,start,end,height,target_height) VALUES(?,?,?,?,?,?,?,?,?,?)");
        for(const auto& r:reports){const QVariant values[]{r.request,r.ticketRequest,r.ticketNumber,r.owner,r.ticket,r.detailsRoot,r.start,r.end,r.height,r.targetHeight};
            for(int i=0;i<10;++i)q.bindValue(i,values[i]);if(!q.exec())return false;}
        return true;
    }
    static QString columns(){return QStringLiteral("height,block,time,kind,coin,owner,request,ticket_number,gap,lower,merit,claimed_at");}
    static Award award(const QSqlQuery& q){Award a;a.height=q.value(0).toInt();a.block=q.value(1).toString();a.time=q.value(2).toLongLong();a.kind=Kind(q.value(3).toInt());a.coin=q.value(4).toLongLong();a.owner=q.value(5).toString();a.request=q.value(6).toString();
        a.ticketNumber=q.value(7).toString();a.gap=q.value(8).toULongLong();a.lower=q.value(9).toString();if(!q.value(10).isNull())a.merit=q.value(10).toDouble();a.claimedAt=q.value(11).toInt();return a;}
    static QString where(const Filter& f){QStringList terms;if(!f.owner.isEmpty())terms<<"owner=?";if(!f.ticket.isEmpty())terms<<"ticket_number=?";return terms.isEmpty()?QString():" WHERE "+terms.join(" AND ");}
    static void bind(QSqlQuery& q,const Filter& f){if(!f.owner.isEmpty())q.addBindValue(f.owner);if(!f.ticket.isEmpty())q.addBindValue(f.ticket);}
    static bool writeAwards(QSqlDatabase& db,const BlockRewards& block){
        QSqlQuery q(db),sum(db);q.prepare("INSERT INTO award(height,position,block,time,kind,coin,owner,request,ticket_number,gap,lower,merit,claimed_at) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?)");
        sum.prepare("INSERT INTO total(kind,rows,coin) VALUES(?,1,?) ON CONFLICT(kind) DO UPDATE SET rows=rows+1,coin=coin+excluded.coin");
        for(int i=0;i<block.awards.size();++i){const auto& a=block.awards[i];const QVariant values[]{block.height,i,block.hash,block.time,int(a.kind),a.coin,a.owner,a.request,a.ticketNumber,a.gap,a.lower,std::isfinite(a.merit)?QVariant(a.merit):QVariant(),a.claimedAt};
            for(int k=0;k<13;++k)q.bindValue(k,values[k]);if(!q.exec())return false;
            sum.bindValue(0,int(a.kind));sum.bindValue(1,a.coin);if(!sum.exec())return false;}
        return true;
    }
    static QByteArray packAwards(const QVector<Award>& awards){QByteArray bytes;QDataStream s(&bytes,QIODevice::WriteOnly);s.setVersion(QDataStream::Qt_6_0);s<<qint32(awards.size());
        for(const auto& a:awards)s<<qint32(a.kind)<<a.coin<<a.owner<<a.request<<a.ticketNumber<<a.gap<<a.lower<<a.merit<<qint32(a.claimedAt);return bytes;}
    static bool unpackAwards(const QByteArray& bytes,BlockRewards& b){QDataStream s(bytes);s.setVersion(QDataStream::Qt_6_0);qint32 count{};s>>count;if(count<0||count>bytes.size())return false;
        for(qint32 i=0;i<count;++i){Award a;qint32 kind{},claimed{};s>>kind>>a.coin>>a.owner>>a.request>>a.ticketNumber>>a.gap>>a.lower>>a.merit>>claimed;if(s.status()!=QDataStream::Ok||kind<0||kind>qint32(Kind::Audit))return false;
            a.kind=Kind(kind);a.claimedAt=claimed;a.height=b.height;a.block=b.hash;a.time=b.time;b.awards.append(a);}
        return s.status()==QDataStream::Ok;}
    bool attach(){
        name_="pgn-rewards-"+QUuid::createUuid().toString(QUuid::WithoutBraces);auto db=QSqlDatabase::addDatabase("QSQLITE",name_);db.setDatabaseName(path_);if(!db.open())return false;
        QSqlQuery q(db);
        for(const auto* sql:{"PRAGMA journal_mode=WAL","PRAGMA synchronous=NORMAL","PRAGMA busy_timeout=250",
            "CREATE TABLE IF NOT EXISTS meta(key TEXT PRIMARY KEY,value) WITHOUT ROWID",
            "CREATE TABLE IF NOT EXISTS block(height INTEGER PRIMARY KEY,hash TEXT NOT NULL,time INTEGER NOT NULL,target INTEGER NOT NULL,gold INTEGER NOT NULL,explained INTEGER NOT NULL,problem TEXT,awards BLOB NOT NULL)",
            "CREATE TABLE IF NOT EXISTS award(height INTEGER NOT NULL,position INTEGER NOT NULL,block TEXT NOT NULL,time INTEGER NOT NULL,kind INTEGER NOT NULL,coin INTEGER NOT NULL,owner TEXT,request TEXT,ticket_number TEXT,gap INTEGER,lower TEXT,merit REAL,claimed_at INTEGER,PRIMARY KEY(height,position)) WITHOUT ROWID",
            "CREATE INDEX IF NOT EXISTS award_owner ON award(owner,height DESC)","CREATE INDEX IF NOT EXISTS award_ticket ON award(ticket_number,kind,merit)","CREATE INDEX IF NOT EXISTS award_gold ON award(height DESC) WHERE kind<=1",
            "CREATE TABLE IF NOT EXISTS total(kind INTEGER PRIMARY KEY,rows INTEGER NOT NULL,coin INTEGER NOT NULL)",
            "CREATE TABLE IF NOT EXISTS report(request TEXT PRIMARY KEY,ticket_request TEXT,ticket_number TEXT,owner TEXT,ticket TEXT,details_root TEXT,start TEXT,end TEXT,height INTEGER NOT NULL,target_height INTEGER NOT NULL) WITHOUT ROWID"})
            if(!q.exec(QString::fromLatin1(sql)))return false;
        if(!q.exec("SELECT value FROM meta WHERE key='identity'"))return false;
        if(q.next()){if(q.value(0).toString()!=identity_)return false;}
        else if(!setMeta(db,"identity",identity_))return false;
        return open_=true;
    }
    QString name_,path_,identity_;bool open_{};
};
}
