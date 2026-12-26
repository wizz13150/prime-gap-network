#pragma once
#include "social/social_ranked_range.h"
#include "social/social_chain_gold.h"
#include "social/social_data.h"
#include "social/social_miner_career.h"
#include "ui/block_rewards.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QThreadPool>
#include "ui/reward_sqlite.h"
#include <QDateTime>
#include <QSet>
#include <QTimeZone>
#include <QVariant>
#include <algorithm>
#include <atomic>
#include <memory>

namespace pgn::ui::rewards {
// What the explorer read from the chain, kept on disk (Alex 20 Dec 2026: the same speed after three years of blocks).
// As every block index does (Bitcoin Core's indexes, electrs, mempool): one transaction per block, the last block read
// with its hash, and the reading goes on from there. The chain stays the only authority: a hash that is no longer in the
// chain, another genesis, another format or a damaged file empties the store and everything is read again.
// It is the only place the rewards live: every answer costs what it shows, never the length of the chain.
class RewardStore {
public:
    static constexpr int Format=6;
    // Format 6 (23 Dec 2026): the search of 551f12d3 went back to 1.48e20 and ticket 1 is there now, so every ticket
    // found before stands 8,000 numbers higher (TicketMoveBack551f12d3 in the node). Nothing else changed: the numbers
    // are rewritten here at once, and the chain is not read again.
    static constexpr qint64 MovedTickets=8000;
    static constexpr qint64 JournalBytes=4*1024*1024;  // the journal is moved into the file from this length on
    // Golds, rosettes (Silver, Bronze, Rust) and audit pay, as the Rewards table filters them.
    enum class Group { All=-1,Golds,Rosettes,Audits };
    static constexpr Group groupOf(Kind kind){return kind==Kind::Gold||kind==Kind::Quadrigantium?Group::Golds:kind==Kind::Audit?Group::Audits:Group::Rosettes;}
    struct Filter { QStringList owners;QString ticket;Group group{Group::All}; }; // owners: the addresses of one person; none, the whole chain
    struct Totals { qint64 gold{},rosette{},audit{};qint64 golds{},rosettes{},audits{}; qint64 rows()const{return golds+rosettes+audits;} };
    struct Last { int height{};QString hash;QByteArray ledger; };
    // Gold, Silver, Bronze and Rust paid to one ticket, and the best merit of its Golds (below zero when it has none).
    struct Ticket { QList<int> counts{0,0,0,0};double goldMerit{-1};quint64 goldGap{}; }; // of its best Gold
    // One block in one line: its Gold, the rosettes and the coins it pays.
    struct Summary { int height{};QString hash;qint64 time{},target{};bool gold{};QString owner;quint64 gap{};double merit{std::nan("")};int rosettes[3]{};qint64 rosetteCoins{},coins{};
        double searched{};   // positions of the ranges settled in the PowerSeconds before this block, itself included
        double power()const{return searched/double(PowerSeconds);} };
    static constexpr qint64 PowerSeconds=3*3600;
    struct Settled { Report report;QList<int> paid{0,0,0,0}; };   // Gold, Silver, Bronze, Rust paid to it so far
    struct Miner { QString owner;qint64 last100{},last1000{},golds{},rosettes{},coins{};int first{},last{},addresses{}; };
    RewardStore()=default;
    ~RewardStore(){close();}
    RewardStore(const RewardStore&)=delete;RewardStore& operator=(const RewardStore&)=delete;
    bool ready()const{return open_;}
    // Without a directory the same tables live in memory, for this run only.
    bool open(const QString& directory,const QString& genesis,const QByteArray& policy){
        close();if(genesis.size()!=64)return false;
        identity_=genesis+":"+QString::number(Format)+":"+QString::fromLatin1(policy.toHex());
        before_=genesis.startsWith("551f12d3bf09cd5a")?genesis+":5:"+QString::fromLatin1(policy.toHex()):QString{};
        if(directory.isEmpty()){path_=":memory:";return attach();}
        if(!QDir().mkpath(directory))return false;
        path_=QDir(directory).filePath(genesis.left(16)+"-rewards.sqlite");
        if(attach())return true;
        // Damaged or of another chain or format: it only repeats the chain, so it starts again empty. A file that another
        // program holds, a full disk or a disk that errs says nothing against what the file keeps: it stays as it is.
        const bool worthless=why_==SQLITE_CORRUPT||why_==SQLITE_NOTADB||why_==SQLITE_ERROR||why_==SQLITE_MISMATCH||why_==SQLITE_CONSTRAINT;
        close();if(!worthless)return false;
        for(const auto* end:{"","-wal","-shm"})QFile::remove(path_+QString::fromLatin1(end));
        return attach();
    }
    // The last opening was refused because another program holds the file: it is worth trying again.
    bool held()const{return !open_&&(why_==SQLITE_BUSY||why_==SQLITE_LOCKED);}
    // The same file, read beside the interface by the thread that opens it here. Nothing for a store kept in memory.
    QString file()const{return path_==":memory:"?QString{}:path_;}
    bool openToRead(const QString& file){
        close();if(file.isEmpty())return false;path_=file;
        if(sqlite3_open_v2(file.toUtf8().constData(),&db_,SQLITE_OPEN_READONLY|SQLITE_OPEN_NOMUTEX,nullptr)!=SQLITE_OK){close();return false;}
        sqlite3_busy_timeout(db_,1000);return open_=true;
    }
    // The blocks kept for this chain, shown before the node answers (Alex, 24 Dec 2026): read only, nothing of the file is
    // written, repaired or emptied. The genesis commits to its own coinbase: the chain and the format are enough to know the
    // file, and its policy is compared when it is opened to be written.
    bool openKept(const QString& directory,const QString& genesis){
        if(directory.isEmpty()||genesis.size()!=64)return false;const auto file=QDir(directory).filePath(genesis.left(16)+"-rewards.sqlite");
        if(!QFileInfo::exists(file)||!openToRead(file))return false;
        {auto db=base();if(meta(db,"identity").toString().startsWith(genesis+":"+QString::number(Format)+":"))return true;}close();return false;
    }
    // A store kept in memory, copied whole: another thread then reads the copy while the interface goes on.
    QByteArray image()const{sqlite3_int64 size=0;auto* raw=open_?sqlite3_serialize(db_,"main",&size,0):nullptr;const QByteArray copy=raw?QByteArray(reinterpret_cast<const char*>(raw),qsizetype(size)):QByteArray();sqlite3_free(raw);return copy;}
    bool openImage(const QByteArray& image){
        close();if(image.isEmpty())return false;path_=":memory:";
        if(sqlite3_open_v2(":memory:",&db_,SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE|SQLITE_OPEN_NOMUTEX,nullptr)!=SQLITE_OK){close();return false;}
        auto* raw=static_cast<unsigned char*>(sqlite3_malloc64(sqlite3_uint64(image.size())));if(!raw){close();return false;}std::copy(image.cbegin(),image.cend(),reinterpret_cast<char*>(raw));
        if(sqlite3_deserialize(db_,"main",raw,image.size(),image.size(),SQLITE_DESERIALIZE_FREEONCLOSE|SQLITE_DESERIALIZE_READONLY)!=SQLITE_OK){close();return false;}return open_=true;
    }
    // The same file, for the thread that keeps the pages of reports: the interface never waits for that write.
    bool openToKeepReports(const QString& file){
        close();if(file.isEmpty())return false;path_=file;
        if(sqlite3_open_v2(file.toUtf8().constData(),&db_,SQLITE_OPEN_READWRITE|SQLITE_OPEN_NOMUTEX,nullptr)!=SQLITE_OK){close();return false;}
        sqlite3_busy_timeout(db_,5000);auto db=base();SqlQuery q(db);return open_=q.exec("PRAGMA synchronous=NORMAL")&&q.exec("PRAGMA wal_autocheckpoint=0")&&q.exec("PRAGMA journal_size_limit=2097152");
    }
    void close(){open_=false;if(!db_)return;sqlite3_close_v2(db_);db_=nullptr;}
    QString lastError()const{return error_;}
    void clear(){if(!open_)return;auto db=base();SqlQuery q(db);q.exec("PRAGMA busy_timeout=2000");db.transaction();  // a page of reports may be being kept beside
        for(const auto* table:{"block","report","award","total","ranked","audited","summary"})q.exec(QString("DELETE FROM %1").arg(QString::fromLatin1(table)));q.exec("DELETE FROM meta WHERE key<>'identity' AND key<>'era'");setMeta(db,"era",era(db)+1);if(!db.commit())db.rollback();q.exec("PRAGMA busy_timeout=250");}
    // Counts the times the store was emptied: a page of reports asked before that is not kept after it.
    qint64 era()const{auto db=base();return era(db);}
    // False until one whole pass brought every report with its auditors, and while a pass was cut short.
    bool reportsComplete()const{if(!open_)return true;auto db=base();return meta(db,"audited").toBool()&&!meta(db,"pass_open").toBool();}

    // ---- Writing ----
    // One transaction per block: its rewards, the running totals and the ledger that expects the next block.
    bool add(const BlockRewards& block,qint64 target,const QByteArray& ledger){
        if(!open_)return false;auto db=base();if(!db.transaction())return false;
        const bool kept=[&]{SqlQuery q(db);q.prepare("INSERT INTO block(height,hash,time,target,gold,explained,problem) VALUES(?,?,?,?,?,?,?)");
            q.addBindValue(block.height);q.addBindValue(text(block.hash));q.addBindValue(block.time);q.addBindValue(target);q.addBindValue(block.gold);q.addBindValue(block.explained);q.addBindValue(text(block.problem));return q.exec();}()
            &&writeAwards(db,block)&&summarise(db,block.height)&&setMeta(db,"ledger",ledger);
        if(kept&&db.commit()){tidy();return true;}db.rollback();return false;
    }
    // The node lists the newest reports first. A pass over its list ends at the first report a finished pass already
    // brought. A pass cut short (Horizon closed) goes on where it was: its number and how far it read are kept.
    struct ReportsStep { bool kept{},done{};int next{}; };
    // One page of the list, read at this offset. The answer says where the next page starts, or that the pass is over.
    ReportsStep keepReports(const QVector<Report>& reports,int offset,bool whole,qint64 era){
        if(!open_)return {};auto db=base();era_=era;if(this->era(db)!=era)return {};
        if(offset==0){if(!beginReports(whole))return {};}else{pass_=meta(db,"pass").toLongLong();joins_=meta(db,"joins").toBool();}
        bool joined=false,again=false;const int read=offset+int(reports.size());const int reached=meta(db,"reached").toInt();
        if(!addReports(reports,&joined,&again))return {};
        if(joined||reports.size()<100)return {endReports(),true,0};
        if(read>reached&&!setMeta(db,"reached",read))return {};
        // The new reports are read: the ones this pass read before it was cut are passed over, but for one page of margin.
        return {true,false,again?std::max(read,reached-100):read};
    }
    bool beginReports(bool whole=false){
        if(!open_)return false;auto db=base();const bool cut=meta(db,"pass_open").toBool();if(cut&&!whole&&meta(db,"reached").toInt()>0){pass_=meta(db,"pass").toLongLong();joins_=meta(db,"joins").toBool();return true;}
        pass_=meta(db,"pass").toLongLong()+1;// Until 21 Dec 2026 the reports without a Gold were kept without their ticket number: the list is read whole once.
        joins_=!whole&&!cut&&meta(db,"numbered").toBool()
            &&meta(db,"audited").toBool();  // 23 Dec 2026: the auditors are kept too, the list is read whole once more
        return setMeta(db,"pass",pass_)&&setMeta(db,"joins",joins_)&&setMeta(db,"reached",0);
    }
    // joined: this page reached the reports of an earlier pass. again: it holds reports this very pass already read.
    bool addReports(const QVector<Report>& reports,bool* joined=nullptr,bool* again=nullptr){
        bool met=false;if(joined)*joined=false;if(!open_)return false;auto db=base();if(!db.transaction())return false;
        const bool kept=[&]{if(era_>=0&&era(db)!=era_)return false;
            SqlQuery seen(db),mine(db),q(db),audit(db);audit.prepare("INSERT OR REPLACE INTO audited(request,slot,auditor) VALUES(?,?,?)");seen.prepare("SELECT 1 FROM report WHERE request=? AND pass<?");mine.prepare("SELECT 1 FROM report WHERE request=? AND pass=?");
            q.prepare("INSERT OR REPLACE INTO report(request,ticket_request,ticket_number,owner,ticket,details_root,start,end,height,target_height,pass) VALUES(?,?,?,?,?,?,?,?,?,?,?)");
            for(const auto& r:reports){
                if(joins_&&!met){seen.bindValue(0,text(r.request));seen.bindValue(1,pass_);if(!seen.exec())return false;met=seen.next();seen.finish();}
                if(again&&!*again){mine.bindValue(0,text(r.request));mine.bindValue(1,pass_);if(!mine.exec())return false;*again=mine.next();mine.finish();}
                const QVariant values[]{text(r.request),text(r.ticketRequest),text(r.ticketNumber),text(r.owner),text(r.ticket),text(r.detailsRoot),text(r.start),text(r.end),r.height,r.targetHeight,pass_};
                for(int i=0;i<11;++i)q.bindValue(i,values[i]);if(!q.exec())return false;
                for(int slot=0;slot<r.auditors.size();++slot){audit.bindValue(0,text(r.request));audit.bindValue(1,slot);audit.bindValue(2,text(r.auditors[slot]));if(!audit.exec())return false;}}
            return setMeta(db,"pass_open",!met);}();
        if(kept&&db.commit()){tidy();if(joined)*joined=met;return true;}db.rollback();return false;
    }
    // The list is read. A Gold read before its report settled gets its ticket now that the report is known.
    bool endReports(){
        if(!open_)return false;auto db=base();if(!db.transaction())return false;SqlQuery q(db);
        if(q.exec("UPDATE award SET ticket_number=(SELECT ticket_number FROM report WHERE report.request=award.request) "
                  "WHERE ticket_number='' AND request<>'' AND EXISTS(SELECT 1 FROM report WHERE report.request=award.request AND ticket_number<>'')")
           &&setMeta(db,"pass_open",false)&&setMeta(db,"reached",0)&&setMeta(db,"numbered",true)&&setMeta(db,"audited",true)&&db.commit())return true;
        db.rollback();return false;
    }

    // ---- What the ledger asks while it reads a block ----
    qint64 target(int height)const{SqlQuery q(base());q.prepare("SELECT target FROM block WHERE height=?");q.addBindValue(height);return q.exec()&&q.next()?q.value(0).toLongLong():-1;}
    Report report(const QString& request)const{const auto found=reports("request",request);return found.isEmpty()?Report{}:found.first();}
    QVector<Report> ticketReports(const QString& request)const{return request.isEmpty()?QVector<Report>{}:reports("ticket_request",request);}

    // ---- What the views show ----
    // The last block read, or nothing when the store is empty.
    std::optional<Last> last()const{
        if(!open_)return {};SqlQuery q(base());Last out;if(!q.exec("SELECT height,hash FROM block ORDER BY height DESC LIMIT 1")||!q.next())return {};
        out.height=q.value(0).toInt();out.hash=q.value(1).toString();q.finish();auto db=base();out.ledger=meta(db,"ledger").toByteArray();return out;
    }
    // One block, unless the chain now has another one at this height.
    std::optional<BlockRewards> block(int height,const QString& hash)const{
        if(!open_)return {};SqlQuery q(base());q.prepare("SELECT time,gold,explained,problem FROM block WHERE height=? AND hash=?");q.addBindValue(height);q.addBindValue(hash);if(!q.exec()||!q.next())return {};
        BlockRewards b;b.height=height;b.hash=hash;b.time=q.value(0).toLongLong();b.gold=q.value(1).toBool();b.explained=q.value(2).toBool();b.problem=q.value(3).toString();
        q.prepare("SELECT "+columns()+" FROM award WHERE height=? ORDER BY position");q.addBindValue(height);if(q.exec())while(q.next())b.awards.append(award(q));return b;
    }
    int unexplained()const{if(!open_)return 0;SqlQuery q(base());return q.exec("SELECT COUNT(*) FROM block WHERE explained=0")&&q.next()?q.value(0).toInt():0;}
    // Newest block first, in payment order inside a block.
    QVector<Award> page(const Filter& filter,qint64 offset,int limit)const{
        QVector<Award> out;if(!open_)return out;SqlQuery q(base());q.setForwardOnly(true);
        q.prepare("SELECT "+columns()+" FROM award"+where(filter)+" ORDER BY height DESC,position LIMIT ? OFFSET ?");bind(q,filter);q.addBindValue(limit);q.addBindValue(offset);
        if(q.exec())while(q.next())out.append(award(q));return out;
    }
    Totals totals()const{return totals(Filter{});}
    Totals totals(const Filter& filter)const{
        // Kept up to date block after block for the chain and for each miner; one ticket is a handful of rows.
        Totals t;if(!open_)return t;SqlQuery q(base());const bool one=!filter.ticket.isEmpty();
        if(one){q.prepare("SELECT grp,COUNT(*),SUM(coin) FROM award"+where(filter)+" GROUP BY grp");bind(q,filter);}
        else{q.prepare("SELECT grp,SUM(rows),SUM(coin) FROM total WHERE "+(filter.owners.isEmpty()?QString("owner=''"):among(filter.owners))+QString(filter.group==Group::All?"":" AND grp=?")+" GROUP BY grp");for(const auto& owner:filter.owners)q.addBindValue(text(owner));if(filter.group!=Group::All)q.addBindValue(int(filter.group));}
        if(q.exec())while(q.next()){const auto rows=q.value(1).toLongLong(),coin=q.value(2).toLongLong();
            switch(Group(q.value(0).toInt())){case Group::Golds:t.golds=rows;t.gold=coin;break;case Group::Rosettes:t.rosettes=rows;t.rosette=coin;break;default:t.audits=rows;t.audit=coin;}}
        return t;
    }
    // "lower:gap" of every rosette the chain paid to this ticket.
    // Named index: left to itself the planner walks every rosette of the chain for each ticket (22 Dec 2026: 10 s for 200
    // tickets, 15 ms with it).
    // read, when given, is set to false if the store could not answer (closed, or without its index): an empty answer
    // then never means "nothing paid", which would count every paid rosette as waiting.
    QSet<QString> paidRosettes(const QString& number,bool* read=nullptr)const{
        QSet<QString> out;if(!open_){if(read)*read=false;return out;}if(number.isEmpty())return out;
        SqlQuery q(base());if(!q.prepare("SELECT lower,gap FROM award INDEXED BY award_ticket WHERE ticket_number=? AND grp=?")){if(read)*read=false;return out;}
        q.addBindValue(number);q.addBindValue(int(Group::Rosettes));
        if(!q.exec()){if(read)*read=false;return out;}
        while(q.next())out.insert(q.value(0).toString()+":"+q.value(1).toString());return out;
    }
    Ticket ticket(const QString& number)const{
        Ticket t;if(!open_||number.isEmpty())return t;SqlQuery q(base());q.prepare("SELECT kind,COUNT(*),MAX(merit),gap FROM award WHERE ticket_number=? GROUP BY kind");q.addBindValue(number);
        if(q.exec())while(q.next()){const auto kind=Kind(q.value(0).toInt());const int n=q.value(1).toInt();
            if(groupOf(kind)==Group::Golds){t.counts[0]+=n;if(!q.value(2).isNull()&&q.value(2).toDouble()>t.goldMerit){t.goldMerit=q.value(2).toDouble();t.goldGap=q.value(3).toULongLong();}}
            else if(kind==Kind::Silver)t.counts[1]+=n;else if(kind==Kind::Bronze)t.counts[2]+=n;else if(kind==Kind::Rust)t.counts[3]+=n;}
        return t;
    }
    // Robert, 12 Dec 2026: the best ranges by points, Gold 8, Silver 4, Bronze 2, Rust 1, of a period that starts at
    // from (0: the whole chain). A range belongs to the hour of its first reward; equal points: the best merit first.
    // A range without a Gold is paid under the request of its ticket, not of its report: both lead to its report.
    using RankedRange=social::RankedRange;
    static constexpr int pointsOf(Kind kind){return groupOf(kind)==Group::Golds?8:kind==Kind::Silver?4:kind==Kind::Bronze?2:kind==Kind::Rust?1:0;}
    QVector<RankedRange> bestRanges(qint64 from,int limit)const{
        QVector<RankedRange> out;if(!open_)return out;SqlQuery q(base());q.setForwardOnly(true);
        q.prepare(QString("SELECT r.request,r.owner,r.time,r.points,r.gold,r.silver,r.bronze,r.rust,r.merit,p.ticket_number,p.start,p.end,"
                          "(SELECT count(*) FROM award a WHERE a.grp=0 AND a.request<>'' AND a.request=r.request AND a.kind=%2),(SELECT b.target FROM block b WHERE b.height=p.target_height),(SELECT a.gap FROM award a WHERE a.request<>'' AND a.request=r.request ORDER BY a.merit DESC LIMIT 1) FROM (SELECT * FROM ranked %1ORDER BY points DESC,merit DESC,time LIMIT ?) r "
                          "LEFT JOIN report p ON p.request=COALESCE((SELECT o.request FROM report o WHERE o.request=r.request),"
                          "(SELECT t.request FROM report t WHERE t.ticket_request=r.request AND t.ticket_request<>'' ORDER BY t.height LIMIT 1)) ORDER BY r.points DESC,r.merit DESC,r.time").arg(QString::fromLatin1(from>0?"INDEXED BY ranked_time WHERE time>=? ":"INDEXED BY ranked_points ")).arg(int(Kind::Quadrigantium)));
        if(from>0)q.addBindValue(from);q.addBindValue(limit);if(!q.exec())return out;
        while(q.next()){RankedRange r;r.request=q.value(0).toString();r.owner=q.value(1).toString();r.time=q.value(2).toLongLong();r.points=q.value(3).toInt();for(int i=0;i<4;++i)r.counts[i]=q.value(4+i).toInt();
            if(q.value(8).toDouble()>0)r.merit=q.value(8).toDouble();r.ticketNumber=q.value(9).toString();r.start=q.value(10).toString();r.end=q.value(11).toString();r.quadrigantium=q.value(12).toInt();if(!q.value(13).isNull())r.targetQ16=q.value(13).toLongLong();r.gap=q.value(14).toULongLong();out.append(r);}
        return out;
    }
    // Every block one report found, first Gold and follow-ups, in chain order.
    QList<qint64> goldBlocks(const QString& request)const{
        QList<qint64> out;if(!open_||request.isEmpty())return out;SqlQuery q(base());q.prepare("SELECT height FROM award WHERE request=? AND grp=0 AND request<>'' ORDER BY height");q.addBindValue(request);
        if(q.exec())while(q.next())out.append(q.value(0).toLongLong());return out;
    }
    // Both feeds and their record windows use the same canonical SQLite snapshot.
    QVector<social::ChainGold> cardGolds(int limit,bool* read=nullptr,qint64 now=QDateTime::currentSecsSinceEpoch())const{
        if(read)*read=false;
        if(!open_)return {};
        auto connection=base();
        if(!connection.transaction())return {};
        struct EndRead { SqlBase& connection; ~EndRead(){connection.rollback();} } endRead{connection};
        SqlQuery query(connection);
        QVector<social::ChainGold> out;
        QSet<int> seen;
        const QString fields="SELECT a.height,a.block,a.time,a.owner,a.merit,a.ticket_number,a.gap,a.first,a.best ";
        const QString award="FROM award a ";
        const QString order=" ORDER BY a.height DESC,a.position LIMIT ?";
        const auto append=[&](const QString& sql,std::initializer_list<QVariant> values,bool recordsOnly){
            if(!query.prepare(fields+sql))return false;
            for(const auto& value:values)query.addBindValue(value);
            if(!query.exec())return false;
            while(query.next()){
                social::ChainGold gold;
                gold.height=query.value(0).toInt();
                if(seen.contains(gold.height))continue;
                seen.insert(gold.height);
                gold.block=query.value(1).toString();
                gold.time=query.value(2).toLongLong();
                gold.owner=query.value(3).toString();
                gold.merit=query.value(4).isNull()?-1:query.value(4).toDouble();
                gold.gap=query.value(6).toLongLong()>0?query.value(6).toLongLong():-1;
                gold.judged=true;
                gold.first=query.value(7).toBool();
                gold.best=query.value(8).isNull()?-1:query.value(8).toDouble();
                gold.recordsOnly=recordsOnly;
                gold.ticket=query.value(5).toString();
                if(!recordsOnly)gold.rosettes=gold.ticket.isEmpty()?QList<int>{1,0,0,0}:ticket(gold.ticket).counts;
                out.append(std::move(gold));
            }
            return query.completed();
        };
        if(!append(award+"WHERE a.grp=0"+order,{limit},false)||
           !append(award+"INDEXED BY award_record WHERE a.grp=0 AND "+record()+order,{limit},false))return {};
        // The global champion may precede the recent rows. Read below-threshold records only up to the
        // first threshold record, since every later record must improve on it.
        if(!append(award+"INDEXED BY award_merit WHERE a.grp=0 AND a.merit IS NOT NULL ORDER BY a.merit DESC,a.height LIMIT 1",{},true)||
           !append(award+"WHERE a.grp=0 AND a.best>=0 AND a.merit>a.best AND a.merit<? "
                         "AND a.height<COALESCE((SELECT MIN(height) FROM award INDEXED BY award_record WHERE grp=0 AND "+record()+"),a.height+1)"+order,
                   {social::MeritRecordFloor,limit},true))return {};
        const auto week=social::leaderboardWindowStart(social::Window::Week,now);
        const auto previousWeek=social::leaderboardWindowStart(social::Window::Week,week-1);
        const auto weekEnd=social::leaderboardWindowEnd(social::Window::Week,week);
        if(weekEnd&&!append("FROM block b INDEXED BY block_time CROSS JOIN award a INDEXED BY award_group "
                           "WHERE b.time>=? AND b.time<? AND a.height=b.height AND a.grp=0 AND a.merit IS NOT NULL "
                           "ORDER BY a.height,a.position",{previousWeek,*weekEnd},true))return {};
        std::sort(out.begin(),out.end(),[](const auto& a,const auto& b){return a.height<b.height;});
        if(read)*read=true;
        return out;
    }
    // ---- What the explorer shows of a block, of a ticket and of the miners. Read beside the interface (openToRead). ----
    // The blocks from `from` to `to`, oldest first, each with the power of the network at its time when asked.
    QVector<Summary> summaries(int from,int to,bool power=false)const{
        QVector<Summary> out;if(!open_)return out;SqlQuery q(base());q.setForwardOnly(true);
        q.prepare("SELECT b.height,b.time,b.target,b.gold,s.owner,s.gap,s.merit,s.silver,s.bronze,s.rust,s.rosette_coin,s.coin,b.hash FROM block b LEFT JOIN summary s ON s.height=b.height WHERE b.height BETWEEN ? AND ? ORDER BY b.height");
        q.addBindValue(from);q.addBindValue(to);if(!q.exec())return out;
        while(q.next()){Summary s;s.height=q.value(0).toInt();s.time=q.value(1).toLongLong();s.target=q.value(2).toLongLong();s.gold=q.value(3).toBool();s.owner=q.value(4).toString();s.gap=q.value(5).toULongLong();if(!q.value(6).isNull())s.merit=q.value(6).toDouble();
            for(int i=0;i<3;++i)s.rosettes[i]=q.value(7+i).toInt();s.rosetteCoins=q.value(10).toLongLong();s.coins=q.value(11).toLongLong();s.hash=q.value(12).toString();out.append(s);}
        if(power&&!out.isEmpty())addPower(out);return out;
    }
    // What a Gold was when it was found: every number counts the blocks up to this one only, so it never changes later.
    struct Story { QString owner;double merit{std::nan("")};qint64 since{-1};bool timed{};qint64 weekGolds{},weekBetter{},chainBetter{},nth{};int streak{};bool read{}; };
    static constexpr qint64 WeekSeconds=7*86400;
    Story story(int height)const{
        Story s;if(!open_||height<1)return s;SqlQuery q(base());q.prepare("SELECT time,owner,merit FROM award WHERE height=? AND grp=0 ORDER BY position LIMIT 1");q.addBindValue(height);if(!q.exec()||!q.next()||q.value(2).isNull())return s;
        const auto time=q.value(0).toLongLong();s.owner=q.value(1).toString();s.merit=q.value(2).toDouble();q.finish();
        if(height>1){q.prepare("SELECT time FROM block WHERE height=?");q.addBindValue(height-1);if(q.exec()&&q.next()){s.timed=true;s.since=time-q.value(0).toLongLong();}q.finish();}
        const auto count=[&](const char* sql,std::initializer_list<QVariant> values){q.prepare(QString::fromLatin1(sql));for(const auto& v:values)q.addBindValue(v);const qint64 n=q.exec()&&q.next()?q.value(0).toLongLong():-1;q.finish();return n;};
        s.weekGolds=count("SELECT COUNT(*) FROM award WHERE grp=0 AND height<=? AND time>?",{height,time-WeekSeconds});s.weekBetter=count("SELECT COUNT(*) FROM award WHERE grp=0 AND height<? AND time>? AND merit>?",{height,time-WeekSeconds,s.merit});
        s.chainBetter=count("SELECT COUNT(*) FROM award WHERE grp=0 AND height<? AND merit>=?",{height,s.merit});s.nth=count("SELECT COUNT(DISTINCT height) FROM award WHERE grp=0 AND height<=? AND owner=?",{height,text(s.owner)});
        q.setForwardOnly(true);q.prepare("SELECT owner,height FROM award WHERE grp=0 AND height<=? ORDER BY height DESC,position");q.addBindValue(height);int last=-1;if(q.exec())while(q.next()&&q.value(0).toString()==s.owner){const int h=q.value(1).toInt();s.streak+=h!=last;last=h;}
        s.read=s.weekGolds>=0&&s.weekBetter>=0&&s.chainBetter>=0&&s.nth>=0;return s;
    }
    // The Gold blocks these miners found, newest first, and how many there are.
    struct Found { QVector<Summary> blocks;int total{}; };
    Found foundBy(const QStringList& owners,int offset,int limit)const{
        Found f;if(!open_||owners.isEmpty())return f;SqlQuery q(base());q.setForwardOnly(true);const auto who=QStringList(owners.size(),"?").join(',');
        q.prepare("SELECT COUNT(DISTINCT height) FROM award WHERE grp=0 AND owner IN ("+who+")");for(const auto& o:owners)q.addBindValue(text(o));if(q.exec()&&q.next())f.total=q.value(0).toInt();
        QVector<int> heights;q.prepare("SELECT DISTINCT height FROM award WHERE grp=0 AND owner IN ("+who+") ORDER BY height DESC LIMIT ? OFFSET ?");for(const auto& o:owners)q.addBindValue(text(o));q.addBindValue(limit);q.addBindValue(offset);if(q.exec())while(q.next())heights.append(q.value(0).toInt());
        for(const int h:heights)f.blocks+=summaries(h,h);return f;
    }
    // The height of the oldest block that is not older than this time.
    int heightAt(qint64 time)const{if(!open_)return 0;SqlQuery q(base());q.prepare("SELECT MIN(height) FROM block WHERE time>=?");q.addBindValue(time);return q.exec()&&q.next()?q.value(0).toInt():0;}
    // The rosettes a block inscribed, as the block after it paid them.
    QVector<Award> inscribed(int height)const{
        QVector<Award> out;if(!open_)return out;SqlQuery q(base());q.prepare("SELECT "+columns()+" FROM award INDEXED BY award_claimed WHERE claimed_at=? AND grp=1 ORDER BY height,position");q.addBindValue(height);
        if(q.exec())while(q.next())out.append(award(q));return out;
    }
    // The tickets a block settled: their report and both audits are in it.
    QVector<Settled> settled(int height)const{return settledBy("height",height);}
    QVector<Settled> ticketSettled(const QString& number)const{return number.isEmpty()?QVector<Settled>{}:settledBy("ticket_number",number);}
    // Every miner of a Gold or of a rosette, the most Golds of the last 100 blocks first.
    // Everybody who was ever paid: their names are looked up before a list is written.
    QStringList owners()const{QStringList out;if(!open_)return out;SqlQuery q(base());q.setForwardOnly(true);if(q.exec("SELECT DISTINCT owner FROM total WHERE owner<>''"))while(q.next())out<<q.value(0).toString();return out;}
    // person: the addresses of one person, all their computers together (Alex, 26 Dec 2026). They make one line, under the
    // address that found the most Golds.
    QVector<Miner> miners(int tip,const QStringList& person={})const{
        QVector<Miner> out;if(!open_)return out;QHash<QString,int> at;qint64 most=-1;SqlQuery q(base());q.setForwardOnly(true);
        const auto place=[&](const QString& owner){if(const auto known=at.constFind(owner);known!=at.cend())return *known;int row=-1;if(person.contains(owner))for(const auto& each:person)if(at.contains(each))row=at[each];
            if(row<0){row=int(out.size());Miner m;m.owner=owner;out.append(m);}++out[row].addresses;at.insert(owner,row);return row;};
        if(!q.exec("SELECT owner,grp,rows,coin FROM total WHERE owner<>''"))return out;
        while(q.next()){const auto owner=q.value(0).toString();auto& m=out[place(owner)];const auto rows=q.value(2).toLongLong();m.coins+=q.value(3).toLongLong();
            if(Group(q.value(1).toInt())==Group::Golds){m.golds+=rows;if(person.contains(owner)&&rows>most){most=rows;m.owner=owner;}}else if(Group(q.value(1).toInt())==Group::Rosettes)m.rosettes+=rows;}
        for(const int span:{100,1000}){q.prepare("SELECT owner,COUNT(*) FROM award WHERE grp=0 AND height>? GROUP BY owner");q.addBindValue(tip-span);if(q.exec())while(q.next())if(at.contains(q.value(0).toString()))(span==100?out[at[q.value(0).toString()]].last100:out[at[q.value(0).toString()]].last1000)+=q.value(1).toLongLong();}
        for(auto owner=at.cbegin();owner!=at.cend();++owner)if(auto& m=out[owner.value()];m.golds)for(const bool newest:{false,true}){q.prepare(QString("SELECT height FROM award WHERE owner=? AND grp=0 ORDER BY height%1 LIMIT 1").arg(newest?" DESC":""));q.addBindValue(owner.key());
            if(q.exec()&&q.next()){const int height=q.value(0).toInt();if(newest)m.last=std::max(m.last,height);else if(!m.first||height<m.first)m.first=height;}q.finish();}
        std::sort(out.begin(),out.end(),[](const Miner& a,const Miner& b){return a.last100!=b.last100?a.last100>b.last100:a.golds!=b.golds?a.golds>b.golds:a.rosettes!=b.rosettes?a.rosettes>b.rosettes:a.owner<b.owner;});return out;
    }
    // The best Golds of the chain by merit, best first, with the best merit before each of them.
    struct Best { Award gold;double before{std::nan("")}; };
    // since: only the Golds found after this time; 0 for the whole chain.
    QVector<Best> bestGolds(qint64 offset,int limit,qint64 since=0)const{
        QVector<Best> out;if(!open_)return out;SqlQuery q(base());q.setForwardOnly(true);
        q.prepare("SELECT "+columns()+",best FROM award INDEXED BY award_merit WHERE grp=0 AND merit IS NOT NULL"+QString(since>0?" AND time>?":"")+" ORDER BY merit DESC,height LIMIT ? OFFSET ?");if(since>0)q.addBindValue(since);q.addBindValue(limit);q.addBindValue(offset);
        if(q.exec())while(q.next()){Best b;b.gold=award(q);if(!q.value(14).isNull())b.before=q.value(14).toDouble();out.append(b);}return out;
    }
    // How many Golds of a period answer yes, all of them and not one page.
    template<class Asks> qint64 goldsThat(Asks asks,qint64 since=0)const{
        qint64 n=0;if(!open_)return n;SqlQuery q(base());q.setForwardOnly(true);q.prepare("SELECT gap,lower,merit FROM award WHERE grp=0 AND merit IS NOT NULL AND time>?");q.addBindValue(since);
        if(q.exec())while(q.next())n+=asks(quint64(q.value(0).toLongLong()),q.value(1).toString(),q.value(2).toDouble());return n;
    }
    // The feats of a period, from its Golds read once in chain order.
    struct Feats { qint64 golds{};int bestHeight{};quint64 bestGap{};double best{std::nan("")};QString streakOwner;int streak{},streakEnd{};qint64 fastest{-1},slowest{-1};int fastestHeight{},slowestHeight{};QString day;int dayGolds{},dayHeight{}; };
    // A day is a day of this zone, the days of 23 and 25 hours included.
    Feats feats(qint64 since,const QTimeZone& zone=QTimeZone::utc())const{
        Feats f;if(!open_)return f;SqlQuery q(base());q.setForwardOnly(true);q.prepare("SELECT height,time,owner,merit,gap FROM award WHERE grp=0 AND time>? GROUP BY height ORDER BY height");q.addBindValue(since);if(!q.exec())return f;
        QString last;int run=0,before=0;qint64 at=0,dayFrom=0,dayTo=0,dayKey=0;QMap<qint64,QPair<int,int>> days;
        while(q.next()){const int h=q.value(0).toInt();const auto time=q.value(1).toLongLong();const auto who=q.value(2).toString();++f.golds;if(!q.value(3).isNull()&&!(q.value(3).toDouble()<=f.best)){f.best=q.value(3).toDouble();f.bestHeight=h;f.bestGap=q.value(4).toULongLong();}
            run=who==last&&h==before+1?run+1:1;last=who;if(run>f.streak){f.streak=run;f.streakOwner=who;f.streakEnd=h;}
            // A block may be dated before the one it follows: such a pair says nothing of a speed.
            if(before==h-1&&at>0&&time>at){const auto took=time-at;if(f.fastest<0||took<f.fastest){f.fastest=took;f.fastestHeight=h;}if(took>f.slowest){f.slowest=took;f.slowestHeight=h;}}before=h;at=time;
            if(time<dayFrom||time>=dayTo){const auto date=QDateTime::fromSecsSinceEpoch(time,zone).date();dayFrom=date.startOfDay(zone).toSecsSinceEpoch();dayTo=date.addDays(1).startOfDay(zone).toSecsSinceEpoch();dayKey=date.toJulianDay();}auto& day=days[dayKey];if(!day.first++)day.second=h;}
        for(auto it=days.cbegin();it!=days.cend();++it)if(it->first>f.dayGolds){f.dayGolds=it->first;f.dayHeight=it->second;f.day=QDate::fromJulianDay(it.key()).toString("yyyy-MM-dd");}
        return f;
    }
    // What two miners are compared on.
    struct Figures { Miner miner;double best{std::nan("")};quint64 bestGap{};int streak{};QVector<qint64> golds; };
    Figures figures(const QStringList& owners,int tip)const{
        Figures f;if(!open_||owners.isEmpty())return f;for(const auto& m:miners(tip,owners))if(owners.contains(m.owner))f.miner=m;SqlQuery q(base());q.setForwardOnly(true);q.prepare("SELECT height,time,merit,gap FROM award WHERE grp=0 AND "+among(owners)+" GROUP BY height ORDER BY height");for(const auto& owner:owners)q.addBindValue(text(owner));
        int run=0,before=-1;if(q.exec())while(q.next()){const int h=q.value(0).toInt();run=h==before+1?run+1:1;before=h;f.streak=std::max(f.streak,run);f.golds.append(q.value(1).toLongLong());if(!q.value(2).isNull()&&!(q.value(2).toDouble()<=f.best)){f.best=q.value(2).toDouble();f.bestGap=q.value(3).toULongLong();}}
        std::sort(f.golds.begin(),f.golds.end());return f;
    }
    // The career of a miner, under every key it signs with: one Gold a block, days of UTC. id: its identity in the
    // ranking, the hash of its first key; scripts: the keys its public name declares.
    std::optional<social::MinerCareer> career(const QString& id,QStringList owners)const{
        const auto newest=last();if(!open_||!newest)return {};SqlQuery q(base());q.setForwardOnly(true);
        if(!q.exec("SELECT DISTINCT owner FROM total WHERE grp=0"))return {};
        while(q.next()){const auto owner=q.value(0).toString();if(!owners.contains(owner)&&QCryptographicHash::hash(QByteArray::fromHex(owner.toLatin1()),QCryptographicHash::Sha256).toHex()==id.toLatin1())owners.append(owner);}q.finish();
        social::MinerCareer c;c.tip=newest->height;if(owners.isEmpty())return c;
        const auto who=QStringList(owners.size(),"?").join(',');
        const auto ask=[&](const QString& sql){q.prepare(sql);for(const auto& owner:owners)q.addBindValue(text(owner));return q.exec();};
        const auto day=[](qint64 time){return QDateTime::fromSecsSinceEpoch(time,QTimeZone::utc()).date().toJulianDay();};
        qint64 newestDay=0;q.prepare("SELECT time FROM block WHERE height=?");q.addBindValue(c.tip);if(!q.exec())return {};
        if(q.next()){c.tipTime=q.value(0).toLongLong();newestDay=day(c.tipTime);}q.finish();
        if(!ask("SELECT height,MIN(time) FROM award WHERE grp=0 AND owner IN ("+who+") GROUP BY height ORDER BY height"))return {};
        QMap<qint64,int> days;int run=0,before=-1;
        while(q.next()){const int h=q.value(0).toInt();++c.golds;++days[day(q.value(1).toLongLong())];c.last100+=h>c.tip-100;
            run=h==before+1?run+1:1;before=h;c.longest=std::max(c.longest,run);}
        q.finish();c.streak=before==c.tip?run:0;
        if(!days.isEmpty())for(qint64 at=days.firstKey();at<=std::max(newestDay,days.lastKey());++at)c.days.append({at,days.value(at)});
        const auto gold=[&q]{social::MinerCareer::Gold g;g.height=q.value(0).toInt();g.time=q.value(1).toLongLong();g.gap=q.value(2).toULongLong();if(!q.value(3).isNull())g.merit=q.value(3).toDouble();g.block=q.value(4).toString();g.ticket=q.value(5).toString();return g;};
        const QString fields="SELECT height,time,gap,merit,block,ticket_number,best FROM award WHERE grp=0 AND ";
        if(!ask(fields+"merit IS NOT NULL AND owner IN ("+who+") ORDER BY merit DESC,height LIMIT 1"))return {};
        if(q.next()){c.best=gold();if(!q.value(6).isNull())c.before=q.value(6).toDouble();}q.finish();
        if(!ask(fields+"owner IN ("+who+") ORDER BY height DESC,position"))return {};
        while(q.next())c.recent.append(gold());
        return c;
    }
    // The Golds of the chain above a height, one a block; none where the store starts later.
    std::optional<social::MinedGolds> golds(int above)const{
        const auto newest=last();if(!open_||!newest)return {};SqlQuery q(base());q.setForwardOnly(true);
        q.prepare("SELECT b.height,b.time,b.hash,a.owner,a.gap,a.merit,a.ticket_number,s.silver+s.bronze+s.rust FROM block b LEFT JOIN award a ON a.height=b.height AND a.grp=0 LEFT JOIN summary s ON s.height=b.height WHERE b.height>? GROUP BY b.height ORDER BY b.height");
        q.addBindValue(above);if(!q.exec())return {};social::MinedGolds out;
        while(q.next()){const int height=q.value(0).toInt();if(height<=above)continue;out.resize(height-above);auto& g=out.back();g.time=q.value(1).toLongLong();g.block=q.value(2).toString();
            if(q.value(3).isNull())continue;g.owner=q.value(3).toString();g.gap=q.value(4).toULongLong();if(!q.value(5).isNull())g.merit=q.value(5).toDouble();g.ticket=q.value(6).toString();g.rosettes=q.value(7).toInt();}
        return out;
    }
    // A block whose hash starts with these characters, for the search field.
    int blockLike(const QString& start)const{if(!open_||start.size()<4)return -1;SqlQuery q(base());q.prepare("SELECT height FROM block INDEXED BY block_hash WHERE hash>=? AND hash<? LIMIT 1");q.addBindValue(start);q.addBindValue(start+"g");return q.exec()&&q.next()?q.value(0).toInt():-1;}
private:
    SqlBase base()const{return SqlBase(db_);}
    // Positions searched before each block: the widths of the ranges its window settled, from this node's own reports.
    void addPower(QVector<Summary>& rows)const{
        SqlQuery q(base());q.setForwardOnly(true);
        q.prepare("SELECT b.time,SUM(CAST(r.end AS REAL)-CAST(r.start AS REAL)) FROM block b JOIN report r INDEXED BY report_height ON r.height=b.height WHERE b.height<=? AND b.height>=(SELECT IFNULL(MIN(height),0) FROM block WHERE time>?) GROUP BY b.height ORDER BY b.height");
        q.addBindValue(rows.last().height);q.addBindValue(rows.first().time-PowerSeconds);if(!q.exec())return;
        QVector<QPair<qint64,double>> done;while(q.next())done.append({q.value(0).toLongLong(),q.value(1).toDouble()});
        std::sort(done.begin(),done.end());double sum=0;qsizetype in=0,gone=0;
        for(auto& s:rows){while(in<done.size()&&done[in].first<=s.time)sum+=done[in++].second;while(gone<in&&done[gone].first<=s.time-PowerSeconds)sum-=done[gone++].second;s.searched=gone==in?0:sum;}
    }
    QVector<Settled> settledBy(const char* column,const QVariant& value)const{
        QVector<Settled> out;if(!open_)return out;SqlQuery q(base());
        q.prepare(QString("SELECT request,ticket_request,ticket_number,owner,ticket,details_root,start,end,height,target_height,(SELECT auditor FROM audited a WHERE a.request=report.request AND slot=0),(SELECT auditor FROM audited a WHERE a.request=report.request AND slot=1) FROM report INDEXED BY %1 WHERE %2=? ORDER BY height,length(start),start").arg(QString::fromLatin1(qstrcmp(column,"height")?"report_number":"report_height"),QString::fromLatin1(column)));q.addBindValue(value);
        if(q.exec())while(q.next()){Settled s;auto& r=s.report;r.request=q.value(0).toString();r.ticketRequest=q.value(1).toString();r.ticketNumber=q.value(2).toString();r.owner=q.value(3).toString();r.ticket=q.value(4).toString();r.detailsRoot=q.value(5).toString();
            r.start=q.value(6).toString();r.end=q.value(7).toString();r.height=q.value(8).toInt();r.targetHeight=q.value(9).toInt();for(const int i:{10,11})if(!q.value(i).toString().isEmpty())r.auditors<<q.value(i).toString();out.append(s);}
        for(auto& s:out)s.paid=ticket(s.report.ticketNumber).counts;return out;
    }
    static QString record(){return QString("best IS NOT NULL AND merit>best AND merit>=%1").arg(social::MeritRecordFloor,0,'f',1);}
    // A null QString would be written as NULL, which no comparison of SQL finds again.
    static QVariant text(const QString& s){return s.isNull()?QString(""):s;}
    static QVariant meta(SqlBase& db,const QString& key){SqlQuery q(db);q.prepare("SELECT value FROM meta WHERE key=?");q.addBindValue(key);return q.exec()&&q.next()?q.value(0):QVariant{};}
    static bool setMeta(SqlBase& db,const QString& key,const QVariant& value){SqlQuery q(db);q.prepare("INSERT OR REPLACE INTO meta(key,value) VALUES(?,?)");q.addBindValue(key);q.addBindValue(value);return q.exec();}
    QVector<Report> reports(const char* column,const QString& value)const{
        QVector<Report> out;if(!open_)return out;SqlQuery q(base());q.prepare(QString("SELECT request,ticket_request,ticket_number,owner,ticket,details_root,start,end,height,target_height FROM report WHERE %1=? AND %1<>'' ORDER BY height").arg(QString::fromLatin1(column)));q.addBindValue(value);
        if(q.exec())while(q.next()){Report r;r.request=q.value(0).toString();r.ticketRequest=q.value(1).toString();r.ticketNumber=q.value(2).toString();r.owner=q.value(3).toString();r.ticket=q.value(4).toString();r.detailsRoot=q.value(5).toString();
            r.start=q.value(6).toString();r.end=q.value(7).toString();r.height=q.value(8).toInt();r.targetHeight=q.value(9).toInt();out.append(r);}
        return out;
    }
    static QString columns(){return QStringLiteral("height,block,time,kind,coin,owner,request,ticket_number,gap,lower,merit,claimed_at,pot,shares");}
    static Award award(const SqlQuery& q){Award a;a.height=q.value(0).toInt();a.block=q.value(1).toString();a.time=q.value(2).toLongLong();a.kind=Kind(q.value(3).toInt());a.coin=q.value(4).toLongLong();a.owner=q.value(5).toString();a.request=q.value(6).toString();
        a.ticketNumber=q.value(7).toString();a.gap=q.value(8).toULongLong();a.lower=q.value(9).toString();if(!q.value(10).isNull())a.merit=q.value(10).toDouble();a.claimedAt=q.value(11).toInt();a.pot=q.value(12).toLongLong();a.shares=q.value(13).toInt();return a;}
    static QString among(const QStringList& owners){return "owner IN ("+QStringList(owners.size(),"?").join(',')+")";}
    static QString where(const Filter& f){QStringList terms;if(!f.owners.isEmpty())terms<<among(f.owners);if(!f.ticket.isEmpty())terms<<"ticket_number=?";if(f.group!=Group::All)terms<<"grp=?";return terms.isEmpty()?QString():" WHERE "+terms.join(" AND ");}
    static void bind(SqlQuery& q,const Filter& f){for(const auto& owner:f.owners)q.addBindValue(text(owner));if(!f.ticket.isEmpty())q.addBindValue(f.ticket);if(f.group!=Group::All)q.addBindValue(int(f.group));}
    static bool writeAwards(SqlBase& db,const BlockRewards& block){
        SqlQuery q(db),sum(db);q.prepare("INSERT INTO award(height,position,block,time,kind,grp,coin,owner,request,ticket_number,gap,lower,merit,claimed_at,first,best,pot,shares) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
        sum.prepare("INSERT INTO total(owner,grp,rows,coin) VALUES(?,?,1,?) ON CONFLICT(owner,grp) DO UPDATE SET rows=rows+1,coin=coin+excluded.coin");
        SqlQuery score(db);score.prepare("INSERT INTO ranked(request,owner,time,points,gold,silver,bronze,rust,merit) VALUES(?,?,?,?,?,?,?,?,?) ON CONFLICT(request) DO UPDATE SET "
            "points=points+excluded.points,gold=gold+excluded.gold,silver=silver+excluded.silver,bronze=bronze+excluded.bronze,rust=rust+excluded.rust,merit=MAX(merit,excluded.merit)");
        for(int i=0;i<block.awards.size();++i){const auto& a=block.awards[i];const int group=int(groupOf(a.kind));
            if(const int points=pointsOf(a.kind);points&&!a.request.isEmpty()){
                const QVariant ranked[]{a.request,text(a.owner),block.time,points,int(points==8),int(points==4),int(points==2),int(points==1),std::isfinite(a.merit)?a.merit:0.0};
                for(int k=0;k<9;++k)score.bindValue(k,ranked[k]);if(!score.exec())return false;}
            // What a Gold was when it was found: the first one of its miner, and the best merit of the chain before it.
            QVariant first,best;
            if(group==int(Group::Golds)){SqlQuery had(db);had.prepare("SELECT 1 FROM total WHERE owner=? AND grp=0");had.addBindValue(text(a.owner));if(!had.exec())return false;first=!had.next();
                best=meta(db,"best_merit");if(std::isfinite(a.merit)&&(best.isNull()||a.merit>best.toDouble())&&!setMeta(db,"best_merit",a.merit))return false;}
            const QVariant values[]{block.height,i,text(block.hash),block.time,int(a.kind),group,a.coin,text(a.owner),text(a.request),text(a.ticketNumber),a.gap,text(a.lower),std::isfinite(a.merit)?QVariant(a.merit):QVariant(),a.claimedAt,first,best,a.pot,a.shares};
            for(int k=0;k<18;++k)q.bindValue(k,values[k]);if(!q.exec())return false;
            // The empty owner holds the totals of the whole chain.
            const auto count=[&](const QString& owner){sum.bindValue(0,text(owner));sum.bindValue(1,group);sum.bindValue(2,a.coin);return sum.exec();};
            if(!count({})||(!a.owner.isEmpty()&&!count(a.owner)))return false;}
        return true;
    }
    // The blocks from this height on that have no line yet: the one just written, or those of an earlier version.
    static bool summarise(SqlBase& db,int from){
        SqlQuery q(db);q.prepare("INSERT OR REPLACE INTO summary(height,owner,gap,merit,silver,bronze,rust,rosette_coin,coin) SELECT height,"
            "MAX(CASE WHEN grp=0 THEN owner ELSE '' END),MAX(CASE WHEN grp=0 THEN gap ELSE 0 END),MAX(CASE WHEN grp=0 THEN merit END),SUM(kind=?),SUM(kind=?),SUM(kind=?),SUM(CASE WHEN grp=1 THEN coin ELSE 0 END),SUM(coin) FROM award WHERE height>=? GROUP BY height");
        for(const auto kind:{Kind::Silver,Kind::Bronze,Kind::Rust})q.addBindValue(int(kind));q.addBindValue(from);return q.exec();
    }
    // SQLite waits for the disk when it moves its journal into the file. It did so by itself inside a write, on the
    // interface's thread: up to 0.9 s on a busy disk (measured 22 Dec 2026). Another thread does it now, beside the
    // writes, which it never holds. The order of the writes and what a power cut keeps are the same as before.
    void tidy(){
        if(path_==":memory:"||QFileInfo(path_+"-wal").size()<JournalBytes||tidying_->exchange(true))return;
        QThreadPool::globalInstance()->start([file=path_.toUtf8(),busy=tidying_]{sqlite3* db{};
            if(sqlite3_open_v2(file.constData(),&db,SQLITE_OPEN_READWRITE|SQLITE_OPEN_NOMUTEX,nullptr)==SQLITE_OK){
                sqlite3_busy_timeout(db,1000);sqlite3_exec(db,"PRAGMA synchronous=NORMAL",nullptr,nullptr,nullptr);
                // PASSIVE alone: TRUNCATE holds the writers while it waits for the disk. The next write starts the copied
                // journal over and cuts it by itself (journal_size_limit), without any wait.
                sqlite3_exec(db,"PRAGMA wal_checkpoint(PASSIVE)",nullptr,nullptr,nullptr);}
            sqlite3_close_v2(db);busy->store(false);});
    }
    bool attach(){
        why_=SQLITE_OK;const auto file=path_.toUtf8();
        if(sqlite3_open_v2(file.constData(),&db_,SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE|SQLITE_OPEN_FULLMUTEX,nullptr)!=SQLITE_OK){
            error_=db_?QString::fromUtf8(sqlite3_errmsg(db_)):QString("cannot open %1").arg(path_);why_=db_?sqlite3_errcode(db_):SQLITE_NOMEM;return false;}
        sqlite3_busy_timeout(db_,2000);  // the opening runs beside the interface; the writes that follow wait 250 ms
        auto db=base();SqlQuery q(db);
        const auto failed=[&]{error_=db.error();if(why_==SQLITE_OK)why_=sqlite3_errcode(db_);return false;};
        for(const auto* sql:{"PRAGMA journal_mode=WAL","PRAGMA synchronous=NORMAL","PRAGMA wal_autocheckpoint=0","PRAGMA journal_size_limit=2097152","CREATE TABLE IF NOT EXISTS meta(key TEXT PRIMARY KEY,value) WITHOUT ROWID"})
            if(!q.exec(QString::fromLatin1(sql)))return failed();
        // Another format may hold tables of the same name: the identity is read before anything else is created.
        auto identity=meta(db,"identity");if(identity.isValid()&&identity.toString()==before_){if(!renumber(db))return failed();identity=identity_;}
        if(identity.isValid()&&identity.toString()!=identity_){error_="another chain or format";why_=SQLITE_MISMATCH;return false;}
        for(const auto* sql:{
            "CREATE TABLE IF NOT EXISTS block(height INTEGER PRIMARY KEY,hash TEXT NOT NULL,time INTEGER NOT NULL,target INTEGER NOT NULL,gold INTEGER NOT NULL,explained INTEGER NOT NULL,problem TEXT NOT NULL)",
            "CREATE INDEX IF NOT EXISTS block_unexplained ON block(height) WHERE explained=0",
            "CREATE TABLE IF NOT EXISTS award(height INTEGER NOT NULL,position INTEGER NOT NULL,block TEXT NOT NULL,time INTEGER NOT NULL,kind INTEGER NOT NULL,grp INTEGER NOT NULL,coin INTEGER NOT NULL,owner TEXT NOT NULL,request TEXT NOT NULL,ticket_number TEXT NOT NULL,gap INTEGER NOT NULL,lower TEXT NOT NULL,merit REAL,claimed_at INTEGER NOT NULL,first INTEGER,best REAL,pot INTEGER NOT NULL,shares INTEGER NOT NULL,PRIMARY KEY(height DESC,position)) WITHOUT ROWID",
            "CREATE INDEX IF NOT EXISTS award_group ON award(grp,height DESC,position)","CREATE INDEX IF NOT EXISTS award_owner ON award(owner,height DESC,position)","CREATE INDEX IF NOT EXISTS award_owner_group ON award(owner,grp,height DESC,position)",
            "CREATE INDEX IF NOT EXISTS award_ticket ON award(ticket_number,kind,merit)","CREATE INDEX IF NOT EXISTS award_gold ON award(request,height) WHERE grp=0 AND request<>''","CREATE INDEX IF NOT EXISTS award_late ON award(request) WHERE ticket_number='' AND request<>''",
            "CREATE TABLE IF NOT EXISTS ranked(request TEXT PRIMARY KEY,owner TEXT NOT NULL,time INTEGER NOT NULL,points INTEGER NOT NULL,gold INTEGER NOT NULL,silver INTEGER NOT NULL,bronze INTEGER NOT NULL,rust INTEGER NOT NULL,merit REAL NOT NULL) WITHOUT ROWID",
            "CREATE INDEX IF NOT EXISTS ranked_points ON ranked(points DESC,merit DESC,time)","CREATE INDEX IF NOT EXISTS ranked_time ON ranked(time,points,merit)",
            "CREATE TABLE IF NOT EXISTS total(owner TEXT NOT NULL,grp INTEGER NOT NULL,rows INTEGER NOT NULL,coin INTEGER NOT NULL,PRIMARY KEY(owner,grp)) WITHOUT ROWID",
            "CREATE TABLE IF NOT EXISTS report(request TEXT PRIMARY KEY,ticket_request TEXT NOT NULL,ticket_number TEXT NOT NULL,owner TEXT NOT NULL,ticket TEXT NOT NULL,details_root TEXT NOT NULL,start TEXT NOT NULL,end TEXT NOT NULL,height INTEGER NOT NULL,target_height INTEGER NOT NULL,pass INTEGER NOT NULL) WITHOUT ROWID",
            "CREATE INDEX IF NOT EXISTS report_ticket ON report(ticket_request,height) WHERE ticket_request<>''",
            // 23 Dec 2026, the explorer: who audited, one line per block, and the ways in it needs.
            "CREATE TABLE IF NOT EXISTS audited(request TEXT NOT NULL,slot INTEGER NOT NULL,auditor TEXT NOT NULL,PRIMARY KEY(request,slot)) WITHOUT ROWID",
            "CREATE TABLE IF NOT EXISTS summary(height INTEGER PRIMARY KEY,owner TEXT NOT NULL,gap INTEGER NOT NULL,merit REAL,silver INTEGER NOT NULL,bronze INTEGER NOT NULL,rust INTEGER NOT NULL,rosette_coin INTEGER NOT NULL,coin INTEGER NOT NULL)",
            // An earlier Horizon that empties this file knows nothing of the lines: they go with their blocks.
            "CREATE TRIGGER IF NOT EXISTS summary_gone AFTER DELETE ON block BEGIN DELETE FROM summary WHERE height=OLD.height; END",
            "CREATE INDEX IF NOT EXISTS report_height ON report(height)","CREATE INDEX IF NOT EXISTS report_number ON report(ticket_number)","CREATE INDEX IF NOT EXISTS award_merit ON award(merit DESC,height) WHERE grp=0 AND merit IS NOT NULL","CREATE INDEX IF NOT EXISTS award_claimed ON award(claimed_at) WHERE grp=1","CREATE INDEX IF NOT EXISTS block_time ON block(time)","CREATE INDEX IF NOT EXISTS block_hash ON block(hash)"})
            if(!q.exec(QString::fromLatin1(sql)))return failed();
        if(!q.exec("CREATE INDEX IF NOT EXISTS award_record ON award(height DESC) WHERE grp=0 AND "+record()))return failed();
        if(!identity.isValid()&&!setMeta(db,"identity",identity_))return failed();
        int lines=0;if(q.exec("SELECT IFNULL(MAX(height),0) FROM summary")&&q.next())lines=q.value(0).toInt();q.finish();if(!summarise(db,lines+1))return failed();
        sqlite3_busy_timeout(db_,250);return open_=true;
    }
    // One transaction: the numbers of the awards, of the reports and of the rosettes still waiting, and the new format.
    bool renumber(SqlBase& db){
        if(!db.transaction())return false;SqlQuery q(db);const auto by=QString::number(MovedTickets);bool done=true;
        for(const auto* table:{"award","report"})
            done=done&&(!hasTable(db,table)||q.exec(QString("UPDATE %1 SET ticket_number=CAST(CAST(ticket_number AS INTEGER)+%2 AS TEXT) WHERE ticket_number<>''").arg(QString::fromLatin1(table),by)));
        const auto kept=meta(db,"ledger").toByteArray();
        if(done&&!kept.isEmpty()){Ledger ledger{Policy{}};done=ledger.restore(kept);if(!done)why_=SQLITE_CORRUPT;if(done){ledger.shiftTickets(MovedTickets);done=setMeta(db,"ledger",ledger.save());}}
        if(done&&setMeta(db,"identity",identity_)&&db.commit())return true;if(why_==SQLITE_OK)why_=sqlite3_errcode(db_);db.rollback();return false;
    }
    static qint64 era(SqlBase& db){return meta(db,"era").toLongLong();}
    static bool hasTable(SqlBase& db,const char* name){SqlQuery q(db);q.prepare("SELECT 1 FROM sqlite_master WHERE type='table' AND name=?");q.addBindValue(QString::fromLatin1(name));return q.exec()&&q.next();}
    sqlite3* db_{};QString path_,identity_,before_,error_;bool open_{},joins_{};int why_{};qint64 pass_{},era_{-1};
    std::shared_ptr<std::atomic_bool> tidying_{std::make_shared<std::atomic_bool>(false)};
};
}
