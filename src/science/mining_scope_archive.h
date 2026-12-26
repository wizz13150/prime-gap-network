#pragma once
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QMap>
#include <QSaveFile>
#include <QElapsedTimer>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <stdexcept>

namespace pgn::science {
// One ordered stream for each card: replacement snapshots never add the same prefix twice, and a card that is looked at
// again goes on where it was. Only aggregates and 100 Best/Recent pairs survive a ticket transition.
class MiningScopeArchive {
    static constexpr qint64 maximumBytes=2*1024*1024;
    static constexpr int maximumSources=16;
    struct Source {
        QString stream,ticket,prefix,clockEpoch;qint64 sequence{},observedGolds{},previousGolds{};quint64 activeNs{},clockNs{};bool goldBaseline{};QJsonObject current;
        static Source read(const QJsonObject& data){
            Source out;out.stream=data.value("stream_id").toString();out.ticket=data.value("ticket_id").toString();out.prefix=data.value("prefix").toString();out.sequence=data.value("sequence").toInteger();
            out.current=data.value("current").toObject();out.activeNs=out.current.value("active_time_ns").toString().toULongLong();
            out.clockNs=data.value("clock_ns").toString().toULongLong();out.clockEpoch=data.value("clock_epoch").toString();
            out.observedGolds=out.current.value("observed_golds").toVariant().toLongLong();out.previousGolds=out.current.value("statistics").toObject().value("at_or_above_target").toVariant().toLongLong();
            out.goldBaseline=!out.current.isEmpty();return out;
        }
        QJsonObject written(const QString& device)const{
            return {{"source_device",device},{"stream_id",stream},{"ticket_id",ticket},{"prefix",prefix},{"sequence",sequence},
                {"clock_ns",QString::number(clockNs)},{"clock_epoch",clockEpoch},{"current",current}};
        }
    };
    QString file_,error_,last_;QMap<QString,Source> sources_;  // by card; last_ is the one that spoke last
    QJsonObject base_;std::unique_ptr<QLockFile> lock_;QElapsedTimer saved_;
    QJsonObject retiredCompletionTiming_;
    bool ticketScopedTiming_{};
    bool dirty_{},blocked_{},includeAudits_{};QSet<QString> retiredStreams_;
    static qint64 count(const QJsonValue& value){
        bool ok=false;const auto n=value.toVariant().toLongLong(&ok);
        if(!ok||n<0)throw std::runtime_error("Invalid archive counter");return n;
    }
    static QString addDecimal(QString a,QString b){
        if(a.isEmpty())a="0";if(b.isEmpty())b="0";if(a.size()>40||b.size()>40)throw std::runtime_error("Archive decimal counter exceeds domain");
        QString out;int carry=0;for(int i=a.size()-1,j=b.size()-1;i>=0||j>=0||carry;--i,--j){int n=carry;if(i>=0){if(!a[i].isDigit())throw std::runtime_error("Invalid decimal counter");n+=a[i].digitValue();}if(j>=0){if(!b[j].isDigit())throw std::runtime_error("Invalid decimal counter");n+=b[j].digitValue();}out.prepend(QChar('0'+n%10));carry=n/10;}return out;
    }
    static QString subtractDecimal(const QString& a,const QString& b){
        if(lessUnsigned(a,b))throw std::runtime_error("Archive decimal counter moved backwards");QString out;int borrow=0;
        for(int i=a.size()-1,j=b.size()-1;i>=0;--i,--j){int n=a[i].digitValue()-borrow-(j>=0?b[j].digitValue():0);borrow=n<0;if(borrow)n+=10;out.prepend(QChar('0'+n));}while(out.size()>1&&out[0]=='0')out.remove(0,1);return out;
    }
    static qint64 sum(qint64 a,qint64 b){if(b>std::numeric_limits<qint64>::max()-a)throw std::runtime_error("Archive counter capacity reached");return a+b;}
    static bool lessUnsigned(const QString& a,const QString& b){return a.size()!=b.size()?a.size()<b.size():a<b;}
    static QJsonObject histogram(const QJsonObject& a,const QJsonObject& b,bool intersection){
        if(a.size()>128||b.size()>128)throw std::runtime_error("Histogram exceeds archive budget");
        QJsonObject out;QSet<QString> keys;for(auto i=a.begin();i!=a.end();++i)keys.insert(i.key());for(auto i=b.begin();i!=b.end();++i)keys.insert(i.key());
        for(const auto& key:keys){
            if(intersection&&(!a.contains(key)||!b.contains(key)))continue;
            const auto first=a.value(key),second=b.value(key);
            if(first.isNull()||second.isNull())out.insert(key,QJsonValue(QJsonValue::Null));
            else out.insert(key,QString::number(sum(a.contains(key)?count(first):0,b.contains(key)?count(second):0)));
        }
        return out;
    }
    static QJsonValue rosettes(const QJsonObject& first,const QJsonObject& second){
        const auto a=first.value("rosette_counts"),b=second.value("rosette_counts");
        if(!a.isObject()||!b.isObject())return {};
        QJsonObject out;for(const auto* key:{"gold","silver","bronze","rust","ordinary"}){
            if(!a.toObject().contains(key)||!b.toObject().contains(key))return {};
            out.insert(key,QString::number(sum(count(a.toObject().value(key)),count(b.toObject().value(key)))));
        }return out;
    }
    static QJsonArray combineRows(const QJsonArray& first,const QJsonArray& second,bool best){
        QVector<QJsonObject> rows;QSet<QString> seen;
        for(const auto& array:{first,second}){if(array.size()>100)throw std::runtime_error("Too many archive rows");for(const auto& v:array){auto r=v.toObject();const auto key=r.value("lower_prime").toString()+":"+QString::number(r.value("gap").toInt());if(!seen.contains(key)){seen.insert(key);rows.append(r);}}}
        if(best)std::sort(rows.begin(),rows.end(),[](const auto& a,const auto& b){const auto ag=a.value("gap").toInt(),bg=b.value("gap").toInt();return ag!=bg?ag>bg:lessUnsigned(a.value("lower_prime").toString(),b.value("lower_prime").toString());});
        QJsonArray out;for(int i=0;i<std::min(100,int(rows.size()));++i)out.append(rows[i]);return out;
    }
public:
    explicit MiningScopeArchive(QString file={},bool includeAudits=false,bool ticketScopedTiming=false)
        :file_(std::move(file)),ticketScopedTiming_(ticketScopedTiming),includeAudits_(includeAudits){
        if(file_.isEmpty())return;
        QDir().mkpath(QFileInfo(file_).absolutePath());lock_=std::make_unique<QLockFile>(file_+".lock");
        if(!lock_->tryLock(0)){blocked_=true;error_="Local archive is already open in another window";return;}
        QFile f(file_);if(!f.exists())return;
        if(!f.open(QIODevice::ReadOnly)||f.size()>maximumBytes){blocked_=true;error_="Local archive cannot be read within its storage budget";return;}
        QJsonParseError e;const auto data=QJsonDocument::fromJson(f.readAll(),&e).object();
        if(e.error!=QJsonParseError::NoError||data.value("schema")!="PGN_MINING_SCOPE_ARCHIVE_V1"){blocked_=true;error_="Local archive format is invalid; file retained";return;}
        for(const auto& value:data.value("retired_streams").toArray())retiredStreams_.insert(value.toString());
        base_=data.value("base").toObject();
        for(const auto& value:data.value("other_sources").toArray())if(sources_.size()<maximumSources-1)sources_.insert(value.toObject().value("source_device").toString(),Source::read(value.toObject()));
        last_=data.value("source_device").toString();
        if(auto source=Source::read(data);!source.stream.isEmpty()||!source.current.isEmpty())sources_.insert(last_,source);
        retiredCompletionTiming_=data.value("retired_completion_timing").toObject();
        if(ticketScopedTiming_&&data.value("completion_timing_source")!="durable_ticket"){
            // Earlier Gold sessions could carry a resident GPU clock spanning
            // several tickets. Preserve those values for diagnosis and start
            // the mean with newly verified per-ticket durations.
            const auto retire=[this](QJsonObject& scope,const QString& key){
                if(scope.isEmpty())return;
                retiredCompletionTiming_.insert(key,QJsonObject{{"tickets",scope.value("completed_timed_tickets")},
                    {"duration_ns",scope.value("completed_compute_time_ns")}});
                scope.insert("completed_timed_tickets","0");
                scope.insert("completed_compute_time_ns","0");
            };
            retire(base_,"base");for(auto& source:sources_)retire(source.current,"current");dirty_=true;
        }
    }
    ~MiningScopeArchive(){flush();}
    const QString& error()const{return error_;}
    static QJsonObject merge(const QJsonObject& older,const QJsonObject& newer){
        if(older.isEmpty())return newer;if(newer.isEmpty())return older;
        auto a=older.value("statistics").toObject(),b=newer.value("statistics").toObject();
        const bool same=a.value("statistics_target").isDouble()&&a.value("statistics_target")==b.value("statistics_target");
        QJsonObject stats{{"rosette_counts",rosettes(a,b)},{"count_total",QString::number(sum(count(a.value("count_total")),count(b.value("count_total"))))},{"at_or_above_target",QString::number(sum(count(a.value("at_or_above_target")),count(b.value("at_or_above_target"))))},{"threshold_counts",histogram(a.value("threshold_counts").toObject(),b.value("threshold_counts").toObject(),true)},{"merit_band_counts",histogram(a.value("merit_band_counts").toObject(),b.value("merit_band_counts").toObject(),false)},{"statistics_target",same?a.value("statistics_target"):QJsonValue()},{"mixed_targets",!same}};
        return {{"statistics",stats},{"best",combineRows(older.value("best").toArray(),newer.value("best").toArray(),true)},{"recent",combineRows(newer.value("recent").toArray(),older.value("recent").toArray(),false)},{"ticket_count",QString::number(sum(count(older.value("ticket_count")),count(newer.value("ticket_count"))))},{"completed_tickets",QString::number(sum(older.value("completed_tickets").toVariant().toLongLong(),newer.value("completed_tickets").toVariant().toLongLong()))},{"observed_golds",QString::number(sum(older.value("observed_golds").toVariant().toLongLong(),newer.value("observed_golds").toVariant().toLongLong()))},{"observed_positions",addDecimal(older.value("observed_positions").toString(),newer.value("observed_positions").toString())},{"observed_tests",addDecimal(older.value("observed_tests").toString(),newer.value("observed_tests").toString())},{"positions",addDecimal(older.value("positions").toString(),newer.value("positions").toString())},{"tests",addDecimal(older.value("tests").toString(),newer.value("tests").toString())},{"active_time_ns",addDecimal(older.value("active_time_ns").toString(),newer.value("active_time_ns").toString())},{ "completed_timed_tickets",QString::number(sum(older.value("completed_timed_tickets").toVariant().toLongLong(),newer.value("completed_timed_tickets").toVariant().toLongLong()))},{"completed_compute_time_ns",addDecimal(older.value("completed_compute_time_ns").toString(),newer.value("completed_compute_time_ns").toString())}};
    }
    bool observe(const QJsonObject& frame){
        if(blocked_)return false;
        try{
            const auto role=frame.value("work_role");
            if(role=="audit"&&!includeAudits_){flush();return false;}
            if(!role.isUndefined()&&role!="search"&&!(includeAudits_&&role=="audit"))throw std::runtime_error("Unsupported source activity; discovery archive retained");
            const auto stream=frame.value("stream_id").toString(),ticket=frame.value("ticket_id").toString(),prefix=frame.value("positions").toString();
            const auto sequence=frame.value("local_sequence").toInteger();
            if(stream.isEmpty()||ticket.size()!=64||sequence<1||prefix.isEmpty())throw std::runtime_error("Source archive identity is unavailable");
            const auto device=frame.value("source_device").toString();
            // A file written before the cards had their own streams names none: its ticket goes to the card that goes on with it.
            const auto unnamed=sources_.constFind(QString{});
            const bool adopts=!device.isEmpty()&&!sources_.contains(device)&&unnamed!=sources_.constEnd()&&(unnamed->ticket==ticket||unnamed->stream==stream);
            auto source=sources_.value(adopts?QString{}:device);
            const bool rollover=!source.stream.isEmpty()&&source.stream!=stream;
            if(rollover&&retiredStreams_.contains(stream))throw std::runtime_error("Retired source snapshot ignored; archive retained");
            if(!rollover&&(sequence<source.sequence||(sequence==source.sequence&&!source.ticket.isEmpty()&&source.ticket!=ticket)))throw std::runtime_error("Out-of-order source snapshot; archive retained");
            const bool sameTicket=!source.current.isEmpty()&&ticket==source.ticket;
            if(sameTicket&&!source.prefix.isEmpty()&&lessUnsigned(prefix,source.prefix))throw std::runtime_error("Source prefix moved backwards; archive retained");
            auto current=frame.value("scopes").toObject().value("ticket").toObject();if(current.isEmpty())return false;
            const auto stats=current.value("statistics").toObject();const auto total=count(stats.value("count_total")),above=count(stats.value("at_or_above_target"));qint64 bands=above;
            const auto bins=stats.value("merit_band_counts").toObject(),thresholds=stats.value("threshold_counts").toObject();
            if(bins.size()>128||thresholds.size()>128||!stats.value("statistics_target").isDouble())throw std::runtime_error("Incomplete source statistics");
            for(auto i=bins.begin();i!=bins.end();++i)bands=sum(bands,count(i.value()));if(bands!=total)throw std::runtime_error("Merit histogram does not match source count");
            if(stats.value("rosette_counts").isObject()){
                const auto medals=stats.value("rosette_counts").toObject();qint64 medalsTotal{};
                for(const auto* key:{"gold","silver","bronze","rust","ordinary"}){
                    if(!medals.contains(key))throw std::runtime_error("Incomplete source rosette counts");
                    medalsTotal=sum(medalsTotal,count(medals.value(key)));
                }
                if(medalsTotal!=total||count(medals.value("gold"))!=above)throw std::runtime_error("Source rosette counts disagree with the full histogram");
            }
            for(auto i=thresholds.begin();i!=thresholds.end();++i)if(count(i.value())>total)throw std::runtime_error("Gap histogram exceeds source count");
            current.insert("ticket_count",QString("1"));
            for(const auto& key:{QString("best"),QString("recent")}){
                auto rows=current.value(key).toArray();
                if(rows.size()>100)throw std::runtime_error("Source row budget exceeded");
                for(int i=0;i<rows.size();++i){
                    auto row=rows[i].toObject();
                    // The surrounding ticket changes when these rows enter history.
                    row.insert("ticket_id",ticket);
                    row.insert("target_merit",frame.value("target_merit"));
                    rows[i]=row;
                }
                current.insert(key,rows);
            }
            const auto tests=frame.value("tests").toString("0");
            current.insert("observed_positions",sameTicket?addDecimal(source.current.value("observed_positions").toString(),subtractDecimal(prefix,source.prefix)):QString("0"));
            current.insert("observed_tests",sameTicket?addDecimal(source.current.value("observed_tests").toString(),subtractDecimal(tests,source.current.value("tests").toString("0"))):QString("0"));
            auto nextBase=base_;if(!sameTicket&&!source.current.isEmpty())nextBase=merge(base_,source.current);
            quint64 nextActive=sameTicket?source.activeNs:0;const auto oldClock=sameTicket?source.clockNs:0;const auto oldEpoch=sameTicket?source.clockEpoch:QString{};
            bool clockOk=false;const auto clock=frame.value("compute_time_ns").toString().toULongLong(&clockOk);const auto epoch=frame.value("compute_epoch").toString();
            if(clockOk&&!oldEpoch.isEmpty()&&epoch==oldEpoch&&clock>=oldClock){const auto delta=clock-oldClock;if(delta>std::numeric_limits<quint64>::max()-nextActive)throw std::runtime_error("Invalid active time");nextActive+=delta;}
            qint64 nextGolds=sameTicket?source.observedGolds:0;
            if(sameTicket&&source.goldBaseline){if(above<source.previousGolds)throw std::runtime_error("Source Gold counter moved backwards");nextGolds=sum(nextGolds,above-source.previousGolds);}
            current.insert("observed_golds",QString::number(nextGolds));current.insert("positions",prefix);current.insert("tests",tests);current.insert("active_time_ns",QString::number(nextActive));
            const bool fullPrefix=prefix!="0"&&frame.value("positions_total").isString()&&prefix==frame.value("positions_total").toString();
            const bool completed=(sameTicket&&source.current.value("completed_tickets")=="1")||frame.value("phase")=="Report ready"||fullPrefix;
            current.insert("completed_tickets",completed?QString("1"):QString("0"));
            // A complete search duration is supplied by the durable source,
            // not inferred from whether the UI happened to observe prefix0.
            const auto timing=frame.value("completed_search_timing").toObject();
            const auto duration=timing.value("active_time_ns").toString();bool durationOk=false;
            const auto durationNs=duration.toULongLong(&durationOk);
            const bool sourceMeasured=completed&&timing.value("schema")=="PGN_COMPLETE_SEARCH_TIMING_V1"&&
                timing.value("ticket_id")==ticket&&durationOk&&durationNs>0&&QString::number(durationNs)==duration;
            const bool measuredBefore=sameTicket&&source.current.value("completed_timed_tickets")=="1";
            const bool measured=measuredBefore||sourceMeasured;
            current.insert("completed_timed_tickets",measured?QString("1"):QString("0"));
            current.insert("completed_compute_time_ns",measuredBefore?source.current.value("completed_compute_time_ns"):QJsonValue(sourceMeasured?duration:QString("0")));
            // Commit only after every counter and histogram has validated.
            // A source-root change is a new producer generation, not a new
            // lifetime history. Retired generations cannot be counted twice.
            const bool changed=current!=source.current||ticket!=source.ticket||rollover;
            if(rollover)retiredStreams_.insert(source.stream);
            if(adopts)sources_.remove({});
            if(!adopts&&!sources_.contains(device)&&sources_.size()>=maximumSources){const auto oldest=std::find_if(sources_.begin(),sources_.end(),[&](const auto& each){return &each!=&sources_[last_];});nextBase=merge(nextBase,oldest->current);sources_.erase(oldest);}
            base_=nextBase;source.activeNs=nextActive;source.clockNs=clockOk?clock:oldClock;source.clockEpoch=clockOk?epoch:oldEpoch;source.observedGolds=nextGolds;source.previousGolds=above;source.goldBaseline=true;
            source.stream=stream;source.ticket=ticket;source.sequence=sequence;source.prefix=prefix;source.current=current;sources_.insert(device,source);last_=device;dirty_|=changed;error_.clear();
            if(dirty_&&(!saved_.isValid()||saved_.elapsed()>=5000))flush();return true;
        }catch(const std::exception& e){error_=QString::fromUtf8(e.what());return false;}
    }
    QJsonObject currentScope()const{return sources_.value(last_).current;}
    bool retiredSource(const QString& source)const{return retiredStreams_.contains(source)&&std::none_of(sources_.cbegin(),sources_.cend(),[&](const auto& each){return each.stream==source;});}
    bool currentSource(const QJsonObject& frame)const{const auto source=sources_.value(last_);return !source.current.isEmpty()&&source.ticket==frame.value("ticket_id").toString()&&source.stream==frame.value("stream_id").toString();}
    QJsonObject scope()const{
        try{
            QVector<QJsonObject> parts{base_};
            for(auto each=sources_.cbegin();each!=sources_.cend();++each)if(each.key()!=last_)parts.append(each->current);
            parts.append(sources_.value(last_).current);
            QJsonObject history;for(const auto& part:parts)history=merge(history,part);
            if(!ticketScopedTiming_||history.isEmpty())return history;
            const auto stats=history.value("statistics").toObject();
            const auto observed=count(stats.value("at_or_above_target"));
            QSet<QString> gold;
            for(const auto& part:parts){
                for(const auto* table:{"best","recent"})for(const auto& entry:part.value(table).toArray()){
                    const auto row=entry.toObject();
                    bool ok=false;
                    const auto merit=row.value("merit").toString().toDouble(&ok);
                    const auto target=row.value("target_merit");
                    const auto prime=row.value("lower_prime").toString();
                    const auto gap=row.value("gap").toInteger();
                    if(ok&&target.isDouble()&&target.toDouble()>0&&merit>=target.toDouble()&&!prime.isEmpty()&&gap>0)
                        gold.insert(prime+":"+QString::number(gap));
                }
            }
            // The best list keeps 100 rows, largest gaps first: when its last row is still a Gold, smaller Golds are missing
            // from it and the counter alone is right (Robert, 23 Dec 2026: 100 shown, 401 found).
            // A shorter gap can still be a Gold beside a smaller prime or under a lower target: a full list is only trusted
            // when no gap of its last length could reach the target anywhere above the power of two under its smallest prime.
            const auto best=history.value("best").toArray();const auto last=best.isEmpty()?QJsonObject{}:best.last().toObject();
            bool complete=best.size()<100;
            if(!complete&&last.value("merit").toString().toDouble()<last.value("target_merit").toDouble()&&!stats.value("mixed_targets").toBool()){
                double target=std::numeric_limits<double>::max(),smallest=target;
                for(const auto& entry:best){
                    const auto row=entry.toObject();const auto wanted=row.value("target_merit").toDouble();
                    if(wanted>0)target=std::min(target,wanted);
                    if(const auto prime=row.value("lower_prime").toString().toDouble();prime>1)smallest=std::min(smallest,prime);
                }
                const auto floor=std::floor(std::log2(smallest))*std::log(2.);
                complete=target<std::numeric_limits<double>::max()&&smallest<std::numeric_limits<double>::max()&&
                    last.value("gap").toInteger()<target*floor;
            }
            if(complete&&gold.size()<=observed){
                history.insert("distinct_gold_discoveries",QString::number(gold.size()));
                history.insert("distinct_gold_complete",gold.size()==observed);
            }
            return history;
        }catch(...){return {};}
    }
    void flush(){
        if(file_.isEmpty()||!dirty_||!error_.isEmpty())return;
        QJsonArray retired;auto generations=retiredStreams_.values();std::sort(generations.begin(),generations.end());for(const auto& value:generations)retired.append(value);
        auto state=sources_.value(last_).written(last_);
        state.insert("schema","PGN_MINING_SCOPE_ARCHIVE_V1");state.insert("retired_streams",retired);state.insert("base",base_);
        QJsonArray others;for(auto each=sources_.cbegin();each!=sources_.cend();++each)if(each.key()!=last_)others.append(each->written(each.key()));
        if(!others.isEmpty())state.insert("other_sources",others);
        if(ticketScopedTiming_)state.insert("completion_timing_source","durable_ticket");
        if(!retiredCompletionTiming_.isEmpty())state.insert("retired_completion_timing",retiredCompletionTiming_);
        const auto bytes=QJsonDocument(state).toJson(QJsonDocument::Compact);
        if(bytes.size()>maximumBytes){error_="Local archive storage budget reached; file retained";return;}
        QSaveFile out(file_);if(!out.open(QIODevice::WriteOnly)||out.write(bytes)!=bytes.size()||!out.commit()){error_="Local archive could not be saved; previous file retained";return;}dirty_=false;saved_.restart();
    }
};
}
