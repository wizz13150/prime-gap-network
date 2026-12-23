// MIT. Core-owned split-key vanity sessions. Public GPU work only leaves this PC.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#include "vanity_key_packet.h"
#include <pgn/vanity_orbit_completion.h>
#include <pgn/vanity_prefix_plan.h>
#include <key.h>
#include <key_io.h>
#include <addresstype.h>
#include <base58.h>
#include <pubkey.h>
#include <util/strencodings.h>
#include "pgn_vanity_gpu.h"
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <cstring>
#include <algorithm>
#include <vector>
#include <QSaveFile>
#include <QDir>
#include <QUuid>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QCryptographicHash>
#include <QProcess>
#include <QElapsedTimer>
#include <QDateTime>
#include <QStandardPaths>
#include <QRegularExpression>
#include <array>
#include <bit>
#include <iostream>
#include <memory>
#include <thread>
#include <atomic>
#include <mutex>
#include <chrono>
#include <secp256k1/include/secp256k1.h>
#include <stdexcept>
using namespace pgn::core;
namespace {
void need(bool b,const char* why){if(!b)throw std::runtime_error(why);}
QByteArray compact(const QJsonObject& o){return QJsonDocument(o).toJson(QJsonDocument::Compact);}
void publish(const QJsonObject& o){std::cout<<compact(o).constData()<<std::endl;}
QJsonObject json(const QByteArray& b){need(b.size()<=16384,"Public job exceeds16KiB");QJsonParseError e;const auto d=QJsonDocument::fromJson(b,&e);need(e.error==QJsonParseError::NoError&&d.isObject(),"Malformed job JSON");return d.object();}
QByteArray read(const QString& path,int cap=16384){QFile f(path);need(f.open(QIODevice::ReadOnly)&&f.size()<=cap,"Session file absent or oversized");return f.readAll();}
void write(const QString& path,const QByteArray& bytes){QSaveFile f(path);need(f.open(QIODevice::WriteOnly)&&f.write(bytes)==bytes.size()&&f.commit(),"Atomic session publication failed");}
void seal(const QString& path,const CKey& key){DATA_BLOB in{32,const_cast<BYTE*>(reinterpret_cast<const BYTE*>(key.data()))},out{};need(CryptProtectData(&in,L"PGN vanity private key",nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out),"Windows key protection failed");QByteArray bytes(reinterpret_cast<const char*>(out.pbData),out.cbData);LocalFree(out.pbData);write(path,bytes);}
CKey unseal(const QString& path){const auto bytes=read(path,8192);DATA_BLOB in{DWORD(bytes.size()),reinterpret_cast<BYTE*>(const_cast<char*>(bytes.data()))},out{};need(CryptUnprotectData(&in,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out),"This Windows account cannot open the encrypted session key");CKey key;if(out.cbData==32)key.Set(out.pbData,out.pbData+32,true);SecureZeroMemory(out.pbData,out.cbData);LocalFree(out.pbData);need(key.IsValid(),"Encrypted session key invalid");return key;}
CPubKey pub(const QString& text){const auto bytes=ParseHex(text.toStdString());CPubKey key(bytes.begin(),bytes.end());need(key.size()==33&&key.IsFullyValid(),"Invalid compressed public key");return key;}
struct AddressPlan {
 NativeAddressPolicy addresses;std::string prefix;std::vector<VanityHashRange> ranges;std::optional<LegacyVanityPlan> legacy;QString network;std::string suffix;
};
QJsonArray versions(const std::vector<unsigned char>& values){QJsonArray out;for(auto value:values)out.append(int(value));return out;}
AddressPlan compilePlan(const QString& prefix,const QString& network,const QString& suffix={},bool legacyTestnetWitness=false){
 auto policy=pgn::VanityAddressPolicy(network);
 if(legacyTestnetWitness){need(network=="test","Legacy witness format belongs to testnet");policy.keyhash_alias.reset();}AddressPlan out{policy,prefix.toStdString(),{},std::nullopt,network,{}};
 if(policy.keyhash_alias){const auto& alias=*policy.keyhash_alias;out.legacy=CompileLegacyVanityPrefix({alias.version,alias.required_namespace},out.prefix);out.ranges=out.legacy->ranges;}
 else out.ranges=CompileWitnessVanityPrefix(policy,out.prefix);
 need(!out.ranges.empty(),"No native address supports this prefix");const QString alphabet=policy.keyhash_alias?QString("123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz"):QString("qpzry9x8gf2tvdw0s3jn54khce6mua7l");need(suffix.size()<=(policy.keyhash_alias?32:38),"Vanity suffix exceeds its network bounds");for(const auto c:suffix)need(alphabet.contains(c),"Suffix contains a character outside the address alphabet");out.suffix=suffix.toStdString();return out;
}
AddressPlan plan(const QJsonObject& job){
 const auto schema=job.value("schema").toString();need(schema=="pgn-vanity-public-job-1"||schema=="pgn-vanity-public-job-2"||schema=="pgn-vanity-public-job-3","Unknown public job schema");need(schema=="pgn-vanity-public-job-3"?job.value("suffix").isString():!job.contains("suffix"),"Suffix requires the pattern-aware public job schema");
 const auto network=schema=="pgn-vanity-public-job-1"?QString("main"):job.value("network").toString();const bool legacyTestnetWitness=network=="test"&&schema!="pgn-vanity-public-job-1"&&job.value("version").isArray()&&job.value("version").toArray().isEmpty()&&job.value("hrp")=="tpgn";
 auto selected=compilePlan(job.value("prefix").toString(),network,job.value("suffix").toString(),legacyTestnetWitness);
 const auto expected=selected.addresses.keyhash_alias?versions(selected.addresses.keyhash_alias->version):QJsonArray{};
 need(job.value("version").isArray()&&job.value("version").toArray()==expected,"Job address version differs from its fixed network policy");
 if(schema!="pgn-vanity-public-job-1")need(job.value("hrp").toString()==QString::fromStdString(selected.addresses.hrp),"Job address prefix differs from its network policy");
 return selected;
}
std::string encodeCandidate(const CPubKey& key,const AddressPlan& selected){return selected.legacy?EncodeLegacyVanityCandidate(key,selected.legacy->policy):EncodeDestination(WitnessV0KeyHash(key),selected.addresses);}
bool matchesPattern(const AddressPlan& selected,std::string_view address){return address.starts_with(selected.prefix)&&address.ends_with(selected.suffix);}
std::string encodeHashCandidate(const uint32_t* words,const AddressPlan& selected){uint160 hash;for(int i=0;i<5;++i)for(int j=0;j<4;++j)hash.begin()[i*4+j]=static_cast<unsigned char>(words[i]>>(24-j*8));if(selected.legacy){auto bytes=selected.legacy->policy.keyhash_version;bytes.insert(bytes.end(),hash.begin(),hash.end());return EncodeBase58Check(bytes);}return EncodeDestination(WitnessV0KeyHash(hash),selected.addresses);}
bool verifyCandidate(const CPubKey& key,const AddressPlan& selected,const std::string& address){
 if(!matchesPattern(selected,address))return false;
 if(selected.legacy)return VerifyLegacyVanityCandidate(key,*selected.legacy,address);
 return address.starts_with(selected.prefix)&&address==encodeCandidate(key,selected);
}
QJsonObject inspect(const QString& prefix,const QString& network="main",const QString& suffix={}){
 need(prefix.size()>=3&&prefix.size()<=(network=="test"?38:35),"Vanity prefix exceeds its network bounds");const auto selected=compilePlan(prefix,network,suffix);
 const auto required=network=="test"?QString("tpgn"):QString("PGN");need(prefix.startsWith(required),"Keep the fixed network address prefix");const auto sample=encodeHashCandidate(selected.ranges.front().low.data(),selected);const int length=int(sample.size());if(prefix.size()+suffix.size()>length){const int overlap=prefix.size()+suffix.size()-length;need(prefix.right(overlap)==suffix.left(overlap),"Prefix and suffix contradict each other");}if(prefix.size()+suffix.size()>=length){const auto combined=prefix+suffix.right(length-prefix.size());std::string error;const auto destination=DecodeDestination(combined.toStdString(),selected.addresses,error);need(IsValidDestination(destination)&&error.empty(),"A fully specified address has an invalid network or checksum");}
 return {{"status","pattern_ready"},{"prefix",prefix},{"suffix",suffix},{"pattern_modes",QJsonArray{"prefix","suffix","both"}},{"address_length",length},{"network",network},{"hrp",QString::fromStdString(selected.addresses.hrp)},{"version",selected.addresses.keyhash_alias?versions(selected.addresses.keyhash_alias->version):QJsonArray{}},{"format_choices",1},{"native_network_format",true}};
}
uint32_t word(const unsigned char* p){return(uint32_t(p[0])<<24)|(uint32_t(p[1])<<16)|(uint32_t(p[2])<<8)|p[3];}
PV_Point point(CPubKey p){need(p.Decompress(),"Core public point decompression failed");PV_Point out{};for(int i=0;i<8;++i){out.x[i]=word(p.begin()+1+i*4);out.y[i]=word(p.begin()+33+i*4);}return out;}

QString workerDirectory(const QString& id){need(QUuid(id).toString(QUuid::WithoutBraces)==id,"Canonical worker id required");const auto root=QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);need(!root.isEmpty(),"User data folder unavailable");return root+"/PGN/vanity-jobs/"+id;}
struct WorkerReceipt {
 QString directory;QJsonObject record;
 WorkerReceipt(const QJsonObject& job){directory=workerDirectory(job.value("id").toString());need(!QFileInfo::exists(directory+"/worker.json"),"Worker id already used; preserve previous result");need(QDir().mkpath(directory),"Worker directory unavailable");
  FILETIME creation{},exit{},kernel{},user{};need(GetProcessTimes(GetCurrentProcess(),&creation,&exit,&kernel,&user),"Worker identity unavailable");
  const quint64 birth=(quint64(creation.dwHighDateTime)<<32)|creation.dwLowDateTime;
  record={{"schema","pgn-vanity-worker-1"},{"pid",QString::number(GetCurrentProcessId())},{"birth",QString::number(birth)},{"state","running"}};write(directory+"/worker.json",compact(record));
 }
 bool stopped()const{return QFileInfo::exists(directory+"/stop.request");}
 ~WorkerReceipt(){try{record["state"]="finished";write(directory+"/worker.json",compact(record));}catch(...){}}
};
QJsonArray cpuInventory(){
 DWORD bytes{};GetLogicalProcessorInformationEx(RelationProcessorPackage,nullptr,&bytes);need(bytes&&bytes<=1048576,"CPU inventory unavailable");std::vector<unsigned char> storage(bytes);need(GetLogicalProcessorInformationEx(RelationProcessorPackage,reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(storage.data()),&bytes),"CPU inventory failed");
 DWORD_PTR processMask{},systemMask{};need(GetProcessAffinityMask(GetCurrentProcess(),&processMask,&systemMask),"CPU affinity unavailable");QJsonArray rows;unsigned index{};
 for(DWORD offset=0;offset<bytes;){const auto* item=reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(storage.data()+offset);need(item->Size&&item->Size<=bytes-offset,"CPU topology corrupt");
  if(item->Relationship==RelationProcessorPackage)for(WORD group=0;group<item->Processor.GroupCount;++group){const auto a=item->Processor.GroupMask[group];if(a.Group==0){const auto mask=quint64(a.Mask)&quint64(processMask);if(mask)rows.append(QJsonObject{{"id",QString::number(index++)},{"mask",QString::number(mask,16)},{"logical",int(std::popcount(mask))},{"group",0}});}}
  offset+=item->Size;
 }need(!rows.isEmpty(),"No available CPU packages");return rows;
}
int duration(const QString& text){bool ok{};const auto value=text.toInt(&ok);need(ok&&QString::number(value)==text&&value>=0&&value<=300,"Duration must be0(continuous) or1..300for qualification");return value;}
void cpuWorker(const QString& masks,int seconds,const QJsonObject& job){
 need(seconds>=0&&seconds<=300,"Invalid CPU duration");const auto selected=plan(job);const auto seed=pub(job.value("public_seed").toString());const auto available=cpuInventory();quint64 combined{};std::unique_ptr<WorkerReceipt> receipt;if(job.value("remote_worker").toBool())receipt=std::make_unique<WorkerReceipt>(job);if(receipt&&receipt->stopped()){publish({{"status","cancelled"}});return;}
 for(const auto& text:masks.split(',')){bool ok{};const auto mask=text.toULongLong(&ok,16);need(ok&&mask&&QString::number(mask,16)==text,"Canonical CPU mask required");bool found{};for(const auto& row:available)found|=row.toObject().value("mask").toString()==text;need(found&&!(combined&mask),"CPU selection differs from actual topology");combined|=mask;}
 const auto baseText=job.value("step_base").toString("0");bool baseOk{};const auto base=baseText.toULongLong(&baseOk);need(baseOk&&QString::number(base)==baseText&&base<(quint64(1)<<63),"Invalid public step partition");
 const auto requested=job.value("cpu_thread_limit");const unsigned availableThreads=std::popcount(combined);
 unsigned threadLimit=availableThreads;if(!requested.isUndefined()){need(requested.isDouble()&&requested.toInt(-1)>0&&requested.toDouble()==requested.toInt()&&unsigned(requested.toInt())<=availableThreads,"CPU thread limit differs from selected processors");threadLimit=unsigned(requested.toInt());}
 std::atomic<bool> stop{false},failed{false};std::atomic<quint64> hashed{0};std::mutex resultMutex;QJsonObject hit;std::vector<std::thread> threads;QElapsedTimer clock;clock.start();unsigned ordinal{};
 publish({{"status","initializing"},{"public_only",true},{"executor","cpu"},{"threads",int(threadLimit)}});
 for(unsigned bit=0;bit<64&&ordinal<threadLimit;++bit)if(combined&(quint64(1)<<bit)){
  const auto first=base+(quint64(ordinal++)<<40);const auto affinity=DWORD_PTR(quint64(1)<<bit);
  threads.emplace_back([&,first,affinity]{try{
   need(SetThreadAffinityMask(GetCurrentThread(),affinity)!=0,"Selected CPU affinity failed");SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
   auto pk=DeriveVanityOrbitPublic(seed,first,0,false);need(pk.has_value(),"CPU partition starts at infinity");secp256k1_pubkey current{};need(secp256k1_ec_pubkey_parse(secp256k1_context_static,&current,pk->begin(),pk->size()),"CPU public seed invalid");const auto generatorKey=pub("0279be667ef9dcbbac55a06295ce870b07029bfcdb2dce28d959f2815b16f81798");secp256k1_pubkey generator{};need(secp256k1_ec_pubkey_parse(secp256k1_context_static,&generator,generatorKey.begin(),generatorKey.size()),"CPU public generator invalid");
   for(quint64 step=first;!stop&&step-first<(quint64(1)<<40);++step){std::array<unsigned char,33> bytes{};size_t size=bytes.size();need(secp256k1_ec_pubkey_serialize(secp256k1_context_static,bytes.data(),&size,&current,SECP256K1_EC_COMPRESSED)&&size==33,"CPU public serialization failed");const CPubKey candidate(bytes.begin(),bytes.end());const auto hash=candidate.GetID();std::array<uint32_t,5> words{};for(unsigned i=0;i<5;++i)words[i]=word(hash.begin()+i*4);bool possible{};for(const auto& range:selected.ranges)possible|=words>=range.low&&words<=range.high;std::string address;if(possible)try{address=encodeCandidate(candidate,selected);}catch(const std::invalid_argument&){}
    ++hashed;if(!address.empty()&&verifyCandidate(candidate,selected,address)){
     std::lock_guard lock(resultMutex);if(hit.isEmpty())hit={{"status","match"},{"step",QString::number(step)},{"endomorphism",0},{"negated",false},{"public_key",QString::fromStdString(HexStr(candidate))},{"address",QString::fromStdString(address)}};stop=true;break;
    }
    const secp256k1_pubkey* inputs[]{&current,&generator};secp256k1_pubkey next{};need(secp256k1_ec_pubkey_combine(secp256k1_context_static,&next,inputs,2),"CPU public orbit reached infinity");current=next;
   }
  }catch(...){failed=true;stop=true;}});
 }
 QElapsedTimer notice;notice.start();
 while(!stop&&(seconds==0||clock.elapsed()<qint64(seconds)*1000)){std::this_thread::sleep_for(std::chrono::milliseconds(20));if((receipt&&receipt->stopped())||QFileInfo::exists(job.value("cancel_path").toString())){stop=true;break;}if(notice.elapsed()>=500){publish({{"status","searching"},{"executor","cpu"},{"hashed",QString::number(hashed.load())},{"elapsed_ms",clock.elapsed()}});notice.restart();}}
 stop=true;for(auto& thread:threads)thread.join();need(!failed,"Selected CPU worker failed; no result accepted");
 if(!hit.isEmpty()){hit["hashed"]=QString::number(hashed.load());hit["elapsed_ms"]=clock.elapsed();publish(hit);}else publish({{"status","test_duration_elapsed"},{"hashed",QString::number(hashed.load())},{"elapsed_ms",clock.elapsed()}});
}
struct ResourceLease {
 HANDLE handle{INVALID_HANDLE_VALUE};
 explicit ResourceLease(const wchar_t* path){handle=CreateFileW(path,GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);need(handle!=INVALID_HANDLE_VALUE,"Selected GPU is busy or its exclusive resource lease is unavailable");}
 ~ResourceLease(){if(handle!=INVALID_HANDLE_VALUE)CloseHandle(handle);}
 ResourceLease(const ResourceLease&)=delete;
};
struct GpuDeviceLease {
 HANDLE mutex{};bool held{};QString registry,birth;std::unique_ptr<ResourceLease> file;
 explicit GpuDeviceLease(const QString& uuid,const QString& suppliedFile){
  need(QRegularExpression("^[A-Za-z0-9-]{1,100}$").match(uuid).hasMatch(),"GPU lease identity invalid");
  const auto root=QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)+"/PGN/leases";
  need(QDir().mkpath(root),"GPU owner registry unavailable");registry=root+"/"+uuid+".json";
  const auto path=suppliedFile.isEmpty()?root+"/"+uuid+".start.lock":QDir::cleanPath(suppliedFile);
  need(QFileInfo(path).isAbsolute()&&QDir().mkpath(QFileInfo(path).absolutePath()),"GPU lease file location unavailable");
  file=std::make_unique<ResourceLease>(path.toStdWString().c_str());
  const auto name=QString("Global\\PGN68-GPU-")+uuid;mutex=CreateMutexW(nullptr,FALSE,name.toStdWString().c_str());need(mutex,"GPU UUID mutex unavailable");
  const auto result=WaitForSingleObject(mutex,0);if(result!=WAIT_OBJECT_0&&result!=WAIT_ABANDONED){CloseHandle(mutex);mutex=nullptr;throw std::runtime_error("Another compute owner holds this GPU");}held=true;
  try{
   if(QFileInfo::exists(registry)){
    const auto previous=json(read(registry));bool valid{};const auto pid=previous.value("pid").toVariant().toULongLong(&valid);need(valid&&pid<=MAXDWORD,"GPU owner record PID invalid");
    if(pid){HANDLE process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,DWORD(pid));if(!process)need(GetLastError()==ERROR_INVALID_PARAMETER,"Previous GPU owner cannot be inspected");
     else{FILETIME creation{},exit{},kernel{},user{};const bool timed=GetProcessTimes(process,&creation,&exit,&kernel,&user);const auto birth=QString::number((quint64(creation.dwHighDateTime)<<32)|creation.dwLowDateTime);const auto state=WaitForSingleObject(process,0);CloseHandle(process);need(timed&&state!=WAIT_FAILED,"Previous GPU owner status unavailable");need(state!=WAIT_TIMEOUT||birth!=previous.value("birth").toString(),"Previous trusted GPU owner has not closed");}}
   }
   FILETIME creation{},exit{},kernel{},user{};need(GetProcessTimes(GetCurrentProcess(),&creation,&exit,&kernel,&user),"Current GPU owner birth unavailable");
   birth=QString::number((quint64(creation.dwHighDateTime)<<32)|creation.dwLowDateTime);
   write(registry,compact({{"uuid",uuid},{"pid",double(GetCurrentProcessId())},{"birth",birth},{"role","vanity-public-search"},{"image",QCoreApplication::applicationFilePath()}}));
  }catch(...){ReleaseMutex(mutex);CloseHandle(mutex);mutex=nullptr;held=false;throw;}
 }
 ~GpuDeviceLease(){if(mutex){if(held){try{const auto own=json(read(registry));if(own.value("pid").toDouble()==GetCurrentProcessId()&&own.value("birth").toString()==birth)QFile::remove(registry);}catch(...){}ReleaseMutex(mutex);}CloseHandle(mutex);}}
 GpuDeviceLease(const GpuDeviceLease&)=delete;
};
struct GPU {
 HMODULE lib{};decltype(&PV_CreateOrbit)create{};decltype(&PV_RunOrbit)run{};decltype(&PV_Destroy)destroy{};
 explicit GPU(const QString& path){const auto bytes=read(path,1048576);need(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()=="a719a4250b27f51935e998cf415469db0d55044bbac624ecd788adc7a1544233","GPU module fingerprint mismatch");lib=LoadLibraryExW(path.toStdWString().c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);need(lib,"Qualified GPU module unavailable");create=std::bit_cast<decltype(create)>(GetProcAddress(lib,"PV_CreateOrbit"));run=std::bit_cast<decltype(run)>(GetProcAddress(lib,"PV_RunOrbit"));destroy=std::bit_cast<decltype(destroy)>(GetProcAddress(lib,"PV_Destroy"));need(create&&run&&destroy,"GPU ABI missing");}
 ~GPU(){if(lib)FreeLibrary(lib);}
};
void worker(const QString& dll,const QString& uuid,int seconds,const QJsonObject& job){
 need(seconds>=0&&seconds<=300,"Invalid GPU duration");
 GpuDeviceLease gpuLease(uuid,job.value("gpu_lease_file").toString());
 WorkerReceipt receipt(job);if(receipt.stopped()){publish({{"status","cancelled"}});return;}
 const auto selected=plan(job);const auto seed=pub(job.value("public_seed").toString());GPU gpu(dll);
 bool baseOk{};const auto baseText=job.value("step_base").toString("0");const auto stepBase=baseText.toULongLong(&baseOk);need(baseOk&&QString::number(stepBase)==baseText&&stepBase<(quint64(1)<<63),"Invalid GPU public step partition");
 constexpr unsigned count=8192,capacity=count*6;std::vector<PV_Point> points;points.reserve(count);
 publish({{"status","initializing"},{"public_only",true}});
 for(unsigned i=0;i<count;++i){const auto key=DeriveVanityOrbitPublic(seed,stepBase+i,0,false);need(key.has_value(),"Public setup hit infinity; start a new session");points.push_back(point(*key));}
 std::array<unsigned char,32> step{};step[30]=count>>8;step[31]=count&255;CKey publicIncrement;publicIncrement.Set(step.begin(),step.end(),true);const auto increment=point(publicIncrement.GetPubKey());
 std::vector<PV_HashRange> ranges;for(const auto& r:selected.ranges){PV_HashRange v{};std::copy(r.low.begin(),r.low.end(),v.low);std::copy(r.high.begin(),r.high.end(),v.high);ranges.push_back(v);}
 char error[512]{};void* handle{};need(!gpu.create(uuid.toUtf8().constData(),8,128,8,points.data(),&increment,ranges.data(),ranges.size(),capacity,&handle,error,sizeof(error)),error);
 std::unique_ptr<void,decltype(gpu.destroy)> owned(handle,gpu.destroy);std::vector<PV_OrbitMatch> matches(capacity);QElapsedTimer clock,notice;clock.start();notice.start();quint64 hashed{};
 while(seconds==0||clock.elapsed()<qint64(seconds)*1000){if(receipt.stopped()){publish({{"status","cancelled"},{"hashed",QString::number(hashed)}});return;}PV_Result result{};need(!gpu.run(handle,1,matches.data(),capacity,&result,error,sizeof(error)),error);need(!result.overflow&&result.found<=capacity,"GPU result overflow");hashed+=result.hashed;
  for(quint64 i=0;i<result.found;++i){const auto& hit=matches[i];const auto projected=encodeHashCandidate(hit.candidate.hash,selected);if(!matchesPattern(selected,projected))continue;const auto expected=DeriveVanityOrbitPublic(seed,stepBase+hit.candidate.slot,hit.endomorphism,hit.negated!=0);need(expected&&point(*expected).x[0]==hit.candidate.point.x[0],"GPU public result mismatch");const auto full=point(*expected);need(!memcmp(&full,&hit.candidate.point,sizeof(full)),"GPU coordinates differ from Core");std::string address;try{address=encodeCandidate(*expected,selected);}catch(const std::invalid_argument&){continue;}need(address==projected,"GPU public hash differs from Core address");if(!verifyCandidate(*expected,selected,address))continue;
   publish({{"status","match"},{"step",QString::number(stepBase+hit.candidate.slot)},{"endomorphism",int(hit.endomorphism)},{"negated",bool(hit.negated)},{"public_key",QString::fromStdString(HexStr(*expected))},{"address",QString::fromStdString(address)},{"hashed",QString::number(hashed)},{"elapsed_ms",clock.elapsed()}});return;
  }
  if(notice.elapsed()>=250){publish({{"status","searching"},{"hashed",QString::number(hashed)},{"elapsed_ms",clock.elapsed()}});notice.restart();}
 }
 publish({{"status","test_duration_elapsed"},{"hashed",QString::number(hashed)},{"elapsed_ms",clock.elapsed()}});
}
}
int main(int argc,char** argv){QCoreApplication app(argc,argv);try{ECC_Context ecc;const auto a=app.arguments();need(a.size()>=2,"Vanity operation required");
 if(a[1]=="--pattern-self-test"&&a.size()==2){unsigned checks=0;auto check=[&](bool yes){++checks;need(yes,"Pattern public self-test failed");};const auto generator=pub("0279be667ef9dcbbac55a06295ce870b07029bfcdb2dce28d959f2815b16f81798");for(const auto& net:{QString("main"),QString("test")}){const auto fixed=net=="test"?QString("tpgn"):QString("PGN");unsigned tested=0;for(uint64_t step=0;step<1024&&tested<32;++step){auto point=DeriveVanityOrbitPublic(generator,step,0,false);check(point.has_value());auto base=compilePlan(fixed,net);std::string address;try{address=encodeCandidate(*point,base);}catch(const std::invalid_argument&){continue;}++tested;const auto prefix=QString::fromStdString(address.substr(0,fixed.size()+1));const auto suffix=QString::fromStdString(address.substr(address.size()-2));auto selected=compilePlan(prefix,net,suffix);check(verifyCandidate(*point,selected,address));check(!verifyCandidate(*point,selected,address+"1"));auto suffixOnly=compilePlan(fixed,net,suffix);check(verifyCandidate(*point,suffixOnly,address));auto hash=point->GetID();uint32_t words[5];for(unsigned i=0;i<5;++i)words[i]=word(hash.begin()+4*i);check(encodeHashCandidate(words,selected)==address);check(inspect(prefix,net,suffix).value("status")=="pattern_ready");}check(tested==32);for(const auto& bad:{QString("!"),QString(" "),QString("\n"),QString::fromUtf8("é")}){bool rejected=false;try{inspect(fixed,net,bad);}catch(...){rejected=true;}check(rejected);}bool longRejected=false;try{inspect(fixed,net,QString(39,'q'));}catch(...){longRejected=true;}check(longRejected);}publish({{"PASS",true},{"public_only",true},{"checks",int(checks)},{"modes",QJsonArray{"prefix","suffix","both"}},{"networks",QJsonArray{"main","test"}},{"files_created",false},{"GPU_used",false}});return 0;}
 if(a[1]=="--self-test"&&(a.size()==3||(a.size()==4&&a[3]=="legacy-testnet"))){
  const bool legacyTestnet=a.size()==4;
  const auto directory=QDir::cleanPath(a[2]);need(QFileInfo(directory).isAbsolute()&&!QFileInfo::exists(directory),"Self-test requires a new absolute private artifact directory");need(QDir().mkpath(directory),"Self-test directory unavailable");
  unsigned checks{};const auto check=[&](bool b){++checks;need(b,"Vanity session self-test failed");};
  std::array<unsigned char,32> bytes{};bytes[31]=1;CKey known;known.Set(bytes.begin(),bytes.end(),true);
  seal(directory+"/PUBLIC-KEY-ONE.dpapi",known);const auto opened=unseal(directory+"/PUBLIC-KEY-ONE.dpapi");check(opened.GetPubKey()==known.GetPubKey());
  const auto keyPacket=pgn::VanityPrivateKeyPacket(opened,legacyTestnet?QString("test"):QString("main"),legacyTestnet);
  const auto inspected=pgn::InspectVanityPrivateKey(keyPacket.value("private_key").toString(),legacyTestnet?QString("test"):QString("main"));
  auto comparable=keyPacket;if(legacyTestnet)comparable["address"]=inspected.value("address");
  check(inspected==comparable);
  seal(directory+"/key.dpapi",known);
  write(directory+"/address.json",compact({{"status","generated"},{"address",keyPacket.value("address")},{"fixture","PUBLIC KNOWN KEY ONE ONLY"}}));
  write(directory+"/public.json",compact({{"schema","pgn-vanity-public-job-2"},{"network",legacyTestnet?QString("test"):QString("main")},{"hrp",legacyTestnet?QString("tpgn"):QString("pgn")},{"version",legacyTestnet?QJsonArray{}:versions(BasePgnAddressPolicy().keyhash_alias->version)},{"prefix",legacyTestnet?QString("tpgn1q"):QString("PGN")},{"id",QUuid(QFileInfo(directory).fileName()).isNull()?QUuid::createUuid().toString(QUuid::WithoutBraces):QFileInfo(directory).fileName()},{"public_seed",QString::fromStdString(HexStr(known.GetPubKey()))}}));
  const auto testPacket=pgn::VanityPrivateKeyPacket(opened,"test");check(testPacket.value("address").toString().startsWith("tpgn"));check(pgn::InspectVanityPrivateKey(testPacket.value("private_key").toString(),"test")==testPacket);
  check(inspect("tpgn","test").value("network")=="test");

  const LegacyVanityPolicy policy{{164,188,252},"PGN"};const auto selected=CompileLegacyVanityPrefix(policy,"PGN");
  for(unsigned branch=0;branch<3;++branch)for(bool sign:{false,true}){
   const auto pk=DeriveVanityOrbitPublic(known.GetPubKey(),37,branch,sign);check(pk.has_value());
   VanityOrbitMatch m{37,branch,sign,*pk,EncodeLegacyVanityCandidate(*pk,policy)};
   check(CompleteVanityOrbitMatch(opened,selected,m).GetPubKey()==*pk);
   ++m.step;bool refused{};try{CompleteVanityOrbitMatch(opened,selected,m);}catch(const std::invalid_argument&){refused=true;}check(refused);
  }
  const auto leaseId="PGN-VANITY-QA-"+QUuid::createUuid().toString(QUuid::WithoutBraces);
  {GpuDeviceLease first(leaseId,directory+"/lease.lock");bool denied=false;try{GpuDeviceLease second(leaseId,directory+"/lease.lock");}catch(const std::runtime_error&){denied=true;}check(denied);}
  {GpuDeviceLease again(leaseId,directory+"/lease.lock");check(true);}
  for(const auto* name:{"PGNWizz","PGNRobert","PGNALEX","PGNcat"})check(inspect(name).value("status")=="pattern_ready");
  for(const auto* name:{"PGNAlexandre","PGNI","PGNO","PGN0","XXX"}){bool refused{};try{inspect(name);}catch(const std::invalid_argument&){refused=true;}catch(const std::runtime_error&){refused=true;}check(refused);}
  publish({{"status","self_test_passed"},{"checks",int(checks)},{"private_fixture","PUBLIC KNOWN KEY ONE ONLY"},{"gpu_test",false}});return 0;
 }

 if(a[1]=="--check-gpu-lease"&&a.size()==4){GpuDeviceLease lease(a[2],a[3]);publish({{"status","lease_available"},{"GPU_used",false}});return 0;}
 if(a[1]=="--cpu-inventory"&&a.size()==2){publish({{"status","inventory"},{"packages",cpuInventory()}});return 0;}

 if(a[1]=="--inspect-private-key"&&a.size()==2){
  std::string line;need(bool(std::getline(std::cin,line))&&line.size()<=1024,"Bounded private-key input required");
  const auto request=json(QByteArray::fromStdString(line));publish(pgn::InspectVanityPrivateKey(request.value("private_key").toString(),request.value("network").toString("main")));return 0;
 }
 if(a[1]=="--export-key"&&a.size()==3){
  const auto stored=json(read(a[2]+"/address.json"));need(stored.value("status")=="generated","A completed address session is required");
  const auto job=json(read(a[2]+"/public.json"));const auto selected=plan(job);const auto packet=pgn::VanityPrivateKeyPacket(unseal(a[2]+"/key.dpapi"),selected.network,selected.network=="test"&&!selected.addresses.keyhash_alias);
  need(packet.value("address")==stored.value("address"),"Stored address does not belong to the protected private key");
  publish(packet);return 0;
 }
 if(a[1]=="--inspect-session"&&a.size()==3){
  const auto directory=QDir::cleanPath(a[2]);const auto job=json(read(directory+"/public.json")),stored=json(read(directory+"/address.json"));
  const auto id=job.value("id").toString();need(!QUuid(id).isNull()&&QUuid(id).toString(QUuid::WithoutBraces)==id&&QFileInfo(directory).fileName()==id,"Protected session identity invalid");
  need(stored.value("status")=="generated","Protected session has no completed address");const auto selected=plan(job);const auto key=unseal(directory+"/key.dpapi");
  const auto address=QString::fromStdString(EncodeDestination(WitnessV0KeyHash(key.GetPubKey()),selected.addresses));
  need(stored.value("address")==address&&matchesPattern(selected,address.toStdString()),"Protected session address ownership mismatch");
  publish({{"schema","PGN_PROTECTED_SESSION_V1"},{"network",selected.network},{"session_id",id},{"address",address},{"prefix",job.value("prefix")},{"suffix",job.value("suffix").toString()},{"created",QFileInfo(directory+"/address.json").lastModified().toUTC().toString(Qt::ISODateWithMs)}});return 0;
 }

 if(a[1]=="--worker-state"&&a.size()==3){const auto directory=workerDirectory(a[2]);if(!QFileInfo::exists(directory+"/worker.json")){publish({{"status","absent"}});return 0;}auto record=json(read(directory+"/worker.json"));need(record.value("schema")=="pgn-vanity-worker-1","Worker identity unavailable");bool ok{};const auto pid=record.value("pid").toString().toUInt(&ok);need(ok&&pid,"Worker PID invalid");HANDLE handle=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,pid);bool live{};if(handle){FILETIME c{},e{},k{},u{};if(GetProcessTimes(handle,&c,&e,&k,&u)&&WaitForSingleObject(handle,0)==WAIT_TIMEOUT)live=QString::number((quint64(c.dwHighDateTime)<<32)|c.dwLowDateTime)==record.value("birth").toString();CloseHandle(handle);}publish({{"status",live?"running":"finished"},{"id",a[2]}});return 0;}
 if(a[1]=="--cancel-worker"&&a.size()==3){const auto directory=workerDirectory(a[2]);need(QDir().mkpath(directory),"Cancellation directory unavailable");write(directory+"/stop.request","stop\n");publish({{"status","cancel_requested"},{"id",a[2]}});return 0;}
 if(a[1]=="--cpu-worker"&&a.size()==4){std::string line;need(bool(std::getline(std::cin,line))&&line.size()<=16384,"Bounded public CPU job required");cpuWorker(a[2],duration(a[3]),json(QByteArray::fromStdString(line)));return 0;}
 if(a[1]=="--plan"&&(a.size()>=3&&a.size()<=5)){publish(inspect(a[2],a.size()>=4?a[3]:QString("main"),a.size()==5?a[4]:QString{}));return 0;}
 if(a[1]=="--prepare"&&(a.size()>=4&&a.size()<=6)){const auto network=a.size()>=5?a[4]:QString("main");const auto suffix=a.size()==6?a[5]:QString{};const auto inspected=inspect(a[3],network,suffix);const auto base=QDir::cleanPath(a[2]);need(QFileInfo(base).isAbsolute(),"Absolute local session directory required");need(QDir().mkpath(base),"Local session directory unavailable");const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces);need(QDir(base).mkdir(id),"New unique key session directory unavailable");const auto directory=base+"/"+id;CKey seed;seed.MakeNewKey(true);seal(directory+"/seed.dpapi",seed);QJsonObject job{{"schema","pgn-vanity-public-job-3"},{"network",network},{"hrp",inspected.value("hrp")},{"id",id},{"prefix",a[3]},{"suffix",suffix},{"version",inspected.value("version")},{"public_seed",QString::fromStdString(HexStr(seed.GetPubKey()))}};write(directory+"/public.json",compact(job));QJsonObject ready{{"status","prepared"},{"directory",directory},{"job",job},{"network_active",false}};const auto selected=plan(job);std::string address;try{address=encodeCandidate(seed.GetPubKey(),selected);}catch(const std::invalid_argument&){}if(!address.empty()&&verifyCandidate(seed.GetPubKey(),selected,address))ready.insert("local_match",QJsonObject{{"status","match"},{"step","0"},{"endomorphism",0},{"negated",false},{"public_key",QString::fromStdString(HexStr(seed.GetPubKey()))},{"address",QString::fromStdString(address)}});publish(ready);return 0;}
 if(a[1]=="--complete"&&a.size()==3){const auto job=json(read(a[2]+"/public.json"));std::string line;need(bool(std::getline(std::cin,line))&&line.size()<=16384,"Bounded GPU match required");const auto hit=json(QByteArray::fromStdString(line));need(hit.value("status")=="match"&&hit.value("negated").isBool(),"Typed GPU match required");bool ok{};const auto step=hit.value("step").toString().toULongLong(&ok);need(ok&&QString::number(step)==hit.value("step").toString(),"Noncanonical GPU step");const auto endo=hit.value("endomorphism");need(endo.isDouble()&&endo.toDouble()==endo.toInt(-1)&&endo.toInt(-1)>=0&&endo.toInt(-1)<=2,"Invalid orbit branch");const auto seed=unseal(a[2]+"/seed.dpapi");need(seed.GetPubKey()==pub(job.value("public_seed").toString()),"Local seed differs from public job");const auto selected=plan(job);VanityOrbitMatch match{step,unsigned(endo.toInt()),hit.value("negated").toBool(),pub(hit.value("public_key").toString()),hit.value("address").toString().toStdString()};const auto key=selected.legacy?CompleteVanityOrbitMatch(seed,*selected.legacy,match):CompleteVanityOrbitMatch(seed,selected.addresses,selected.prefix,match);const auto native=selected.addresses;std::string addressError;const auto destination=DecodeDestination(match.address,native,addressError);need(addressError.empty()&&EncodeDestination(WitnessV0KeyHash(key.GetPubKey()),native)==match.address&&GetScriptForDestination(destination)==GetScriptForDestination(WitnessV0KeyHash(key.GetPubKey())),"Native PGN address ownership/codec mismatch");need(verifyCandidate(key.GetPubKey(),selected,match.address),"Completed address does not satisfy the requested prefix and suffix");seal(a[2]+"/key.dpapi",key);auto result=hit;result["status"]="generated";result["network_active"]=false;result["key_protection"]="Windows DPAPI current user";result["version"]=job.value("version");result["network"]=selected.network;result["session_id"]=job.value("id");write(a[2]+"/address.json",compact(result));publish(result);return 0;}
 if(a[1]=="--worker"&&a.size()==5){std::string line;need(bool(std::getline(std::cin,line))&&line.size()<=16384,"Bounded public job required");worker(a[2],a[3],duration(a[4]),json(QByteArray::fromStdString(line)));return 0;}
 throw std::runtime_error("Unknown vanity operation");
 }catch(const std::exception& e){publish({{"status","error"},{"error",QString::fromUtf8(e.what()).left(400)}});return 1;}}
