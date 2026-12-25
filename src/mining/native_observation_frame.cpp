#include "mining/native_observation_frame.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSet>
#include <limits>
#include <stdexcept>

namespace pgn::mining {
namespace {
constexpr qsizetype FrameLimit=262144,ChunkLimit=65536;
[[noreturn]] void fail(const char* what){throw std::runtime_error(what);}
bool space(char c){return c==' '||c=='\t'||c=='\r'||c=='\n';}
void skipSpace(const QByteArray& bytes,qsizetype& at){while(at<bytes.size()&&space(bytes[at]))++at;}
qsizetype stringEnd(const QByteArray& bytes,qsizetype at){
    if(at>=bytes.size()||bytes[at]!='"')fail("JSON object key missing");
    while(++at<bytes.size()){if(bytes[at]=='\\')++at;else if(bytes[at]=='"')return at+1;}
    fail("JSON string incomplete");
}
qint64 canonicalInteger(const QByteArray& raw,bool allowNegative=false){
    const auto text=raw.trimmed();const bool negative=allowNegative&&text.startsWith('-');const qsizetype start=negative?1:0;
    if(text.size()==start||(text[start]=='0'&&(negative||text.size()-start>1)))fail("Observation field is not a canonical integer");
    const auto limit=quint64(std::numeric_limits<qint64>::max())+(negative?1:0);quint64 magnitude=0;
    for(qsizetype at=start;at<text.size();++at){const auto c=text[at];if(c<'0'||c>'9'||magnitude>(limit-(c-'0'))/10)fail("Observation field outside signed64 integer domain");magnitude=magnitude*10+(c-'0');}
    if(!negative)return qint64(magnitude);
    return magnitude==limit?std::numeric_limits<qint64>::min():-qint64(magnitude);
}
// QJson remains the JSON grammar authority. Visit only an explicitly selected
// object's immediate fields; opaque nested values are skipped, not interpreted.
template<class Field>void objectFields(const QByteArray& bytes,const Field& field){
    qsizetype at=0;skipSpace(bytes,at);if(at>=bytes.size()||bytes[at++]!='{')fail("Snapshot must be an object");
    QSet<QString> seen;
    while(true){
        skipSpace(bytes,at);if(at>=bytes.size())fail("Snapshot incomplete");if(bytes[at]=='}')break;
        const auto start=at;at=stringEnd(bytes,at);
        const auto key=QJsonDocument::fromJson("["+bytes.mid(start,at-start)+"]").array().at(0).toString();
        if(seen.contains(key))fail("Duplicate observation object field");seen.insert(key);
        skipSpace(bytes,at);if(at>=bytes.size()||bytes[at++]!=':')fail("Snapshot field separator missing");skipSpace(bytes,at);
        const auto valueStart=at;
        if(at<bytes.size()&&bytes[at]=='"')at=stringEnd(bytes,at);
        else if(at<bytes.size()&&(bytes[at]=='{'||bytes[at]=='[')){
            int depth=0;
            do{const auto c=bytes[at];if(c=='"'){at=stringEnd(bytes,at);continue;}if(c=='{'||c=='[')++depth;else if(c=='}'||c==']')--depth;++at;}while(at<bytes.size()&&depth);
        }else while(at<bytes.size()&&bytes[at]!=','&&bytes[at]!='}')++at;
        field(key,bytes.mid(valueStart,at-valueStart));
        skipSpace(bytes,at);if(at<bytes.size()&&bytes[at]==','){++at;continue;}if(at<bytes.size()&&bytes[at]=='}')break;
        fail("Snapshot value separator missing");
    }
}
// Qt preserves canonical int64, but decimal/exponent input may first round to
// a different integer. Retain lexemes for offsets and declared manifest PID.
struct ExactSnapshotOffsets {qint64 first,second;std::optional<qint64> pending;};
ExactSnapshotOffsets offsets(const QByteArray& bytes,const QJsonObject& packet){
    std::optional<qint64> first,next,pending;const auto manifest=packet.value("manifest");
    objectFields(bytes,[&](const QString& key,const QByteArray& value){
        if(key=="offset")first=canonicalInteger(value);
        else if(key=="next_offset")next=canonicalInteger(value);
        else if(key=="pending_bytes")pending=canonicalInteger(value);
        else if(key=="manifest"&&manifest.isObject()){
            objectFields(value,[&](const QString& name,const QByteArray& raw){
                if(name!="pid")return;
                const auto exact=canonicalInteger(raw,true);const auto parsed=manifest.toObject().value("pid");
                if(!parsed.isDouble()||parsed.toInteger()!=exact)fail("Qt manifest PID integer representation mismatch");
            });
        }
    });
    if(!first||!next)fail("Snapshot source offsets absent");return {*first,*next,pending};
}
}

NativeObservationFrame decodeNativeObservationFrame(const QByteArray& document){
    if(document.isEmpty()||document.size()>FrameLimit)fail("Snapshot document bound exceeded/empty");
    if(QString::fromUtf8(document).toUtf8()!=document)fail("Snapshot is not valid UTF8");
    QJsonParseError error;const auto decoded=QJsonDocument::fromJson(document,&error);
    if(error.error!=QJsonParseError::NoError||!decoded.isObject())fail("Malformed snapshot JSON object");
    const auto packet=decoded.object();if(packet.value("schema")!="pgn-runtime-snapshot-1")fail("Snapshot schema mismatch");
    const auto exact=offsets(document,packet);
    if(packet.value("offset").toInteger(-1)!=exact.first||packet.value("next_offset").toInteger(-1)!=exact.second)fail("Qt snapshot integer representation mismatch");
    if(exact.pending&&(!packet.value("pending_bytes").isDouble()||packet.value("pending_bytes").toInteger(-1)!=*exact.pending))fail("Qt snapshot pending integer representation mismatch");
    if(!packet.value("chunk").isString())fail("Snapshot source chunk absent/wrong type");
    const auto text=packet.value("chunk").toString();const auto encoded=text.toLatin1();
    if(QString::fromLatin1(encoded)!=text||encoded.size()>87384)fail("Snapshot source base64 bound/type invalid");
    const auto chunk=QByteArray::fromBase64(encoded);
    if(chunk.size()>ChunkLimit||chunk.toBase64()!=encoded)fail("Snapshot source base64 is not canonical/bounded");
    if(exact.first>std::numeric_limits<qint64>::max()-chunk.size()||exact.second!=exact.first+chunk.size())fail("Snapshot source offset/length mismatch");
    return {packet,exact.first,exact.second,chunk,exact.pending};
}
}
