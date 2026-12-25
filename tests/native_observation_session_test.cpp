#include "mining/native_observation_session.h"
#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QVariant>
#include <QTemporaryDir>
#include <sqlite3.h>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace pgn::mining;
namespace {
int checks=0;
void require(bool ok,const char* message){++checks;if(!ok)throw std::runtime_error(message);}
template<class F> void rejected(F action,const char* message){bool failed=false;try{action();}catch(const std::exception&){failed=true;}require(failed,message);}
const QString device="GPU-11111111-2222-3333-4444-555555555555",run(32,'a'),Booking="11111111-2222-4333-8444-555555555555";
const QByteArray row="[phase0-gpu] GAP merit=1.9000 gap=6 lower=23 upper=29 verified=1 proof=GPU_MR12_EULER_COMPOSITE record=off table=unknown unix_ts=1791982800 time_basis=source_batch_publication\n";
QJsonObject packet(const QString& sourceRun=run,qint64 offset=0,const QByteArray& bytes={}){
    return {{"schema","pgn-runtime-snapshot-1"},{"state","OFF"},{"owned",false},{"operator_stop",false},{"pending_bytes",0},
        {"observed_utc","2026-10-14T18:00:00.000000001Z"},{"offset",offset},{"next_offset",offset+bytes.size()},{"chunk",QString::fromLatin1(bytes.toBase64())},
        {"manifest",QJsonObject{{"schema","pgn-native-process-1"},{"run",sourceRun},{"uuid",device},{"pid",qint64(1234)},
            {"birth","2026-10-14T17:00:00.1234567Z"},{"queued_intent",Booking},{"start","199900000000000000000"},{"end","199901000000000000000"}}},
        // TESTONLY admitted peer DTO; this does not execute a RAW verifier or prove prime coverage.
        {"resume_lineage",QJsonObject{{"schema","pgn-source-resume-lineage-1"},{"ready",true},{"error",""},{"terminal","complete"},
            {"run",sourceRun},{"booking_id",Booking},{"start","199900000000000000000"},{"end","199901000000000000000"},
            {"epochs",1},{"chain_sha256",QString(64,'d')},{"scope","LOCAL_RAW_LINEAGE_COUNTER_DELTAS_NOT_INDEPENDENT_PRIME_COVERAGE"}}},
        {"last_exit",QJsonObject{{"run",sourceRun},{"exit_code",0}}},
        {"completion_candidate",QJsonObject{{"schema","pgn-source-range-completion-1"},{"run",sourceRun},
            {"start","199900000000000000000"},{"end","199901000000000000000"},{"source_positions","1000000000000000"},
            {"source_range_complete",true},{"source_exit_code",0}}}};
}
NativeObservationFrame frame(const QJsonObject& p){return decodeNativeObservationFrame(QJsonDocument(p).toJson(QJsonDocument::Indented));}
void field(QJsonObject& p,const char* name,const QJsonValue& value){auto m=p.value("manifest").toObject();m[name]=value;p["manifest"]=m;}
QString scalar(const QString& path,const char* sql){sqlite3* db{};if(sqlite3_open_v2(path.toUtf8().constData(),&db,SQLITE_OPEN_READONLY,nullptr)!=SQLITE_OK)throw std::runtime_error("fixture database open");sqlite3_stmt* st{};if(sqlite3_prepare_v2(db,sql,-1,&st,nullptr)!=SQLITE_OK)throw std::runtime_error("fixture query");QString value;if(sqlite3_step(st)==SQLITE_ROW)value=QString::fromUtf8(reinterpret_cast<const char*>(sqlite3_column_text(st,0)));sqlite3_finalize(st);sqlite3_close(db);return value;}
QByteArray contents(const QString& path){QFile f(path);if(!f.open(QIODevice::ReadOnly))throw std::runtime_error("fixture source read");return f.readAll();}
QJsonObject wirePacket(qint64 offset=0,const QByteArray& bytes={}){
    return {{"schema","pgn-runtime-snapshot-1"},{"state","OFF"},{"manifest",QJsonValue::Null},
        {"offset",offset},{"next_offset",offset+bytes.size()},{"chunk",QString::fromLatin1(bytes.toBase64())},
        {"pending_bytes",0},{"telemetry_lines",QJsonArray{}}};
}
QByteArray wire(const QJsonObject& p){return QJsonDocument(p).toJson(QJsonDocument::Compact);}
void decodeFrame(){
    const auto cold=decodeNativeObservationFrame(wire(wirePacket()));require(cold.offset==0&&cold.nextOffset==0&&cold.chunk.isEmpty()&&cold.packet.value("manifest").isNull(),"OFF/null/known0 is valid, not a fake run");
    auto localized=wirePacket();const auto message=QString::fromUtf8("Refus : cl\xc3\xa9 inaccessible");
    localized.insert("last_error",QJsonObject{{"error",message}});
    require(decodeNativeObservationFrame(wire(localized)).packet.value("last_error").toObject().value("error")==message,"localized UTF8 diagnostic remains intact without changing OFF authority");
    auto localizedLegacyBytes=wire(localized);localizedLegacyBytes.replace(QByteArray("\xc3\xa9"),QByteArray("\xe9"));
    rejected([&]{decodeNativeObservationFrame(localizedLegacyBytes);},"legacy console bytes are still refused rather than silently repaired by receiver");
    const auto maximum=decodeNativeObservationFrame(wire(wirePacket(std::numeric_limits<qint64>::max())));require(maximum.offset==std::numeric_limits<qint64>::max(),"LLMAX exact through actual Qt6 JSON");
    auto wide=wire(wirePacket(9007199254740993LL));require(decodeNativeObservationFrame(wide).offset==9007199254740993LL,"integer >2^53 remains exact");
    auto rounded=wide;rounded.replace("\"offset\":9007199254740993","\"offset\":9007199254740993.0");
    const auto qtRounded=QJsonDocument::fromJson(rounded).object().value("offset");
    require(qtRounded.toVariant().metaType()==QMetaType::fromType<qlonglong>()&&qtRounded.toInteger()==9007199254740992LL,"real SDK witness: metaType LongLong alone can hide fractional rounding");
    rejected([&]{decodeNativeObservationFrame(rounded);},"fractional lexical alias rejected before rounding can bind a source cursor");
    for(const auto token:{QByteArray("9223372036854775808"),QByteArray("1e3"),QByteArray("-0"),QByteArray("\"0\"")}){auto bad=wire(wirePacket());bad.replace("\"offset\":0","\"offset\":"+token);rejected([&]{decodeNativeObservationFrame(bad);},"noncanonical/out-of-domain offset refused");}
    auto duplicate=wire(wirePacket());duplicate.insert(1,"\"o\\u0066fset\":0,");rejected([&]{decodeNativeObservationFrame(duplicate);},"escaped duplicate key cannot bypass guard");
    auto missing=wirePacket();missing.remove("offset");rejected([&]{decodeNativeObservationFrame(wire(missing));},"missing offset never0");
    const auto pendingZero=decodeNativeObservationFrame(wire(wirePacket()));require(pendingZero.pendingBytes&&*pendingZero.pendingBytes==0,"present pending0 is genuinely known zero");
    auto legacy=wirePacket();legacy.remove("pending_bytes");require(!decodeNativeObservationFrame(wire(legacy)).pendingBytes,"missing pending remains unknown, no compatibility zero invented");
    for(const auto value:{qint64(1),qint64(9007199254740993LL),std::numeric_limits<qint64>::max()}){auto observed=wirePacket();observed.insert("pending_bytes",value);require(decodeNativeObservationFrame(wire(observed)).pendingBytes==value,"pending exact signed64 including wide values");}
    for(const auto token:{QByteArray("0.0"),QByteArray("0.0000000000000001"),QByteArray("9007199254740993.0"),QByteArray("1e3"),QByteArray("-0"),QByteArray("-1"),QByteArray("\"0\""),QByteArray("null"),QByteArray("true"),QByteArray("9223372036854775808")}){auto bad=wire(wirePacket());bad.replace("\"pending_bytes\":0","\"pending_bytes\":"+token);rejected([&]{decodeNativeObservationFrame(bad);},"pending lexical alias/overflow/type cannot round into readiness");}
    auto duplicatePending=wire(wirePacket());duplicatePending.insert(1,"\"pending_\\u0062ytes\":0,");rejected([&]{decodeNativeObservationFrame(duplicatePending);},"escaped duplicate pending key cannot bypass exact field");
    auto nested=wirePacket(9007199254740993LL);nested.insert("opaque",QJsonObject{{"offset",1},{"note","[}, escaped quote\""}});require(decodeNativeObservationFrame(wire(nested)).offset==9007199254740993LL,"nested opaque fields do not spoof top-level offsets");
    // Preserve raw lexemes: a QJsonObject-built fixture would already lose
    // the fractional/rounded declarations this boundary must reject.
    const auto manifestWire=[](const QByteArray& fields){auto raw=wire(wirePacket());raw.replace("\"manifest\":null","\"manifest\":{"+fields+"}");return raw;};
    const auto canonicalPid=decodeNativeObservationFrame(manifestWire("\"pid\":1234"));
    require(canonicalPid.packet.value("manifest").toObject().value("pid").toInteger()==1234,"canonical declared PID remains exact");
    for(const auto token:{QByteArray("9007199254740993.0"),QByteArray("1234.0000000000000001"),QByteArray("1234.0"),QByteArray("1e3"),QByteArray("-0"),QByteArray("9223372036854775808"),QByteArray("-9223372036854775809"),QByteArray("\"1234\""),QByteArray("null"),QByteArray("true")})
        rejected([&]{decodeNativeObservationFrame(manifestWire("\"pid\":"+token));},"PID lexical aliases/type/range rejected before declaration rounding");
    for(const auto value:{std::numeric_limits<qint64>::min(),qint64(-1),qint64(0),qint64(9007199254740993LL),std::numeric_limits<qint64>::max()}){
        const auto exactPid=decodeNativeObservationFrame(manifestWire("\"pid\":"+QByteArray::number(value)));
        require(exactPid.packet.value("manifest").toObject().value("pid").toInteger()==value,"frame preserves signed64 PID; positivity/physical range belongs to admission");
    }
    require(decodeNativeObservationFrame(manifestWire("\"p\\u0069d\":1234")).packet.value("manifest").toObject().value("pid").toInteger()==1234,"single escaped PID key is decoded without aliasing its integer");
    for(const auto fields:{QByteArray("\"pid\":1234,\"pid\":1234"),QByteArray("\"pid\":1234,\"p\\u0069d\":1234"),QByteArray("\"note\":1,\"n\\u006fte\":2")})
        rejected([&]{decodeNativeObservationFrame(manifestWire(fields));},"all decoded duplicate immediate manifest keys rejected");
    auto missingManifest=wirePacket();missingManifest.remove("manifest");
    require(!decodeNativeObservationFrame(wire(missingManifest)).packet.contains("manifest"),"missing manifest remains opaque, not fabricated");
    require(decodeNativeObservationFrame(manifestWire("\"opaque\":{\"pid\":1234.5},\"note\":\"[}, \\\"\"")).packet.value("manifest").toObject().contains("opaque"),"manifest without immediate PID retains opaque nested content");
    for(const auto encodedBad:{QString("A==="),QString("YQ"),QString("YQ==\n")}){auto bad=wirePacket();bad.insert("chunk",encodedBad);rejected([&]{decodeNativeObservationFrame(wire(bad));},"noncanonical base64 held");}
    auto wrong=wirePacket();wrong.insert("next_offset",1);rejected([&]{decodeNativeObservationFrame(wire(wrong));},"offset/length mismatch held");
    const QByteArray completeChunk(65536,'x');
    const auto full=decodeNativeObservationFrame(wire(wirePacket(9007199254740993LL,completeChunk)));
    require(full.chunk==completeChunk&&full.nextOffset==9007199254806529LL,"a complete 64 KiB frame preserves its exact large cursor");
    rejected([&]{decodeNativeObservationFrame(wire(wirePacket(0,completeChunk+'x')));},"oversized decoded chunk refused");
    rejected([&]{decodeNativeObservationFrame(QByteArray(262145,'x'));},"oversized frame document refused");
}
}
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);
    try{
        decodeFrame();
        QTemporaryDir temp;require(temp.isValid(),"temporary directory");const auto database=temp.filePath("history.sqlite");
        {
            SourceHistory history(database);SourceMirror mirror(temp.path());NativeObservationSession session(history,mirror,device);
            auto cold=packet();cold["manifest"]=QJsonValue::Null;
            const auto off=session.consume(frame(cold),{},0,true,false);
            require(off.state==NativeObservationState::Cold&&!off.advance&&off.run.isEmpty(),"cold OFF is not a completion or invented run");
            require(!QFile::exists(mirror.file(run))&&scalar(database,"SELECT COUNT(*) FROM native_source_identities")=="0","cold no source or identity write");
            rejected([&]{session.consume(frame(packet()),{},0,true,false);},"noncold discovery requires explicit selected run");
            for(int n=0;n<11;++n){auto p=packet();switch(n){
                case 0:field(p,"uuid","GPU-99999999-2222-3333-4444-555555555555");break;
                case 1:field(p,"run",QString(32,'b'));break;
                case 2:field(p,"schema","unqualified-process");break;
                case 3:field(p,"start","0199900000000000000000");break;
                case 4:field(p,"end","1");break;
                case 5:field(p,"pid","1234");break;
                case 6:field(p,"pid",0);break;
                case 7:field(p,"birth","not-a-date");break;
                case 8:field(p,"birth","2026-10-14T17:00:00+02:00");break;
                case 9:p.remove("manifest");break;
                case 10:field(p,"pid",qint64(1)<<40);break;
            }rejected([&]{session.consume(frame(p),run,0,true,false);},"bad declared identity held before source mutation");}
            require(history.cursor(run)==0&&!QFile::exists(mirror.file(run)),"identity refusals leave all source bytes untouched");
            auto first=session.consume(frame(packet(run,0,row.left(27))),run,0,true,false);
            require(first.state==NativeObservationState::Source&&first.nextOffset==27&&first.committedOffset==0&&!first.advance,"partial real row conserved but cannot advance");
            require(contents(mirror.file(run))==row.left(27),"partial source exact on disk");
            auto second=session.consume(frame(packet(run,27,row.mid(27))),run,1,true,false);
            require(second.committedOffset==row.size()&&second.displayLines.size()==1&&bool(second.advance),"real decoded frame through durable mirror SQLite then completion gate");
            require(contents(mirror.file(run))==row&&scalar(database,"SELECT COUNT(*) FROM gaps")=="1","complete source and one scientific result exact");
            require(scalar(database,"SELECT unix_ts FROM gaps")=="1791982800"&&scalar(database,"SELECT time_basis FROM gaps")=="source_batch_publication","source clock and basis survive complete adapter");
            require(scalar(database,"SELECT points FROM native_plot_bounds WHERE scope='' AND axis='time'")=="1","actual native timeline indexed");
            const auto ticket=*second.advance;
            require(!session.consume(frame(packet(run,row.size())),run,2,true,false).advance,"in-flight ticket never duplicated");
            require(session.settle(ticket,AdvanceOutcome::UncertainTransport,2).retryable,"uncertain result remains bounded by gate");
            auto retry=packet(run,row.size());retry["observed_utc"]="2026-10-14T18:00:00.000000002Z";
            require(!session.consume(frame(retry),run,10002,true,true).advance,"operator pause dominates completion");
            require(!session.consume(frame(retry),run,10002,false,false).advance,"disabled device dominates completion");
            auto third=session.consume(frame(retry),run,10002,true,false);
            require(third.advance&&third.advance->attempt==2,"new observation after due time produces one second ticket");
            require(session.settle(ticket,AdvanceOutcome::Success,10002).stale,"late old attempt cannot settle new ticket");
            require(session.settle(*third.advance,AdvanceOutcome::Success,10003).held,"success holds this completed run");
            auto changed=packet(run,row.size());field(changed,"end","199902000000000000000");
            rejected([&]{session.consume(frame(changed),run,10004,true,false);},"same run range mutation held");
            require(history.cursor(run)==row.size()&&contents(mirror.file(run))==row,"identity refusal keeps source and cursor exact");
            const auto other=QString(32,'b');auto b=session.consume(frame(packet(other,0,row)),other,10005,true,false);
            require(bool(b.advance)&&b.advance->run==other,"explicit different run gets independent source and gate epoch");
            require(scalar(database,"SELECT COUNT(*) FROM gaps")=="1"&&scalar(database,"SELECT COUNT(*) FROM origins")=="2","same gap across runs deduplicates identity not origins");
            rejected([&]{session.consume(frame(changed),run,10006,true,false);},"durable identity survives switching away and back");
            require(session.settle(*third.advance,AdvanceOutcome::Success,10007).stale,"old run ticket stale after selected run switch");
            cold["offset"]=1;cold["next_offset"]=1;
            rejected([&]{session.consume(frame(cold),{},10008,true,false);},"cold nonzero cursor refused");
        }
        {
            SourceHistory history(database);SourceMirror mirror(temp.path());NativeObservationSession session(history,mirror,device);
            auto changed=packet(run,row.size());field(changed,"pid",qint64(5678));
            rejected([&]{session.consume(frame(changed),run,0,true,false);},"process identity survives actual session and database reopen");
            auto old=session.consume(frame(packet(run,0,row)),run,1,true,false);
            require(old.state==NativeObservationState::ReplayRequired&&old.nextOffset==row.size()&&!old.advance,"old packet after reopen requests cursor, never advances");
            auto p=packet(run,row.size());p["pending_bytes"]=1;
            require(!session.consume(frame(p),run,2,true,false).advance,"remote remaining byte prevents succession");
            p.remove("pending_bytes");require(!session.consume(frame(p),run,3,true,false).advance,"unknown remote remaining bytes never assumed zero");
            require(bool(session.consume(frame(packet(run,row.size())),run,4,true,false).advance),"fresh session proves durable prefix before completion ticket");
            const auto sparse=QString(32,'c');auto missing=session.consume(frame(packet(sparse,99,"x")),sparse,5,true,false);
            require(missing.state==NativeObservationState::ReplayRequired&&missing.nextOffset==0&&!missing.advance&&!QFile::exists(mirror.file(sparse)),"first sparse packet requests zero with no source file");
            const auto rawOnly=QString(32,'d');mirror.append(rawOnly,0,row);
            rejected([&]{session.consume(frame(packet(rawOnly,0,row)),rawOnly,6,true,false);},"unbound legacy raw mirror cannot be silently relabeled");
            require(contents(mirror.file(rawOnly))==row&&history.cursor(rawOnly)==0,"legacy raw refusal retains original bytes without admission");
            const auto indexedOnly=QString(32,'e');history.append(indexedOnly,0,row);
            rejected([&]{session.consume(frame(packet(indexedOnly)),indexedOnly,7,true,false);},"legacy index without source identity requires explicit audit");
            const auto invalid=QString(32,'f');const QByteArray bad="[phase0-gpu] GAP merit=1.9 gap=7 lower=23 upper=29 verified=1\n";
            rejected([&]{session.consume(frame(packet(invalid,0,bad)),invalid,8,true,false);},"scientific mismatch cannot produce a completion ticket");
            require(history.cursor(invalid)==0&&contents(mirror.file(invalid))==bad,"failed scientific admission conserves raw bytes, cursor remains zero");
        }
        std::cout<<"Native observation session: "<<checks<<" checks, 0 failures\n";return 0;
    }catch(const std::exception& e){std::cerr<<"Native observation session failed after "<<checks<<" checks: "<<e.what()<<'\n';return 1;}
}
