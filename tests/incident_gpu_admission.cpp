// Host-only probe. No CUDA headers, driver, worker, GUI, or third-party process.
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcessEnvironment>
#include <QStringList>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <string>

/* CONTROLS */
/* RELEASE */

namespace {
struct cudaUUID_t { char bytes[16]{}; };
struct cudaDeviceProp {
    int major=0,minor=0;
    int multiProcessorCount=1,canMapHostMemory=1,maxThreadsPerBlock=512;
    size_t sharedMemPerBlockOptin=99024,totalGlobalMem=0;
    char name[128]{};
    cudaUUID_t uuid;
};
cudaDeviceProp observed;
int image=0;
constexpr int cudaDeviceMapHost=1;
int cudaGetDeviceCount(int* out){*out=1;return 0;}
int cudaRuntimeGetVersion(int* out){*out=0;return 0;}
int cudaDriverGetVersion(int* out){*out=0;return 0;}
int cudaGetDeviceProperties(cudaDeviceProp* out,int index){*out=observed;return index;}
int cudaSetDeviceFlags(int flags){return flags==cudaDeviceMapHost?0:1;}
int cudaSetDevice(int index){return index;}
#define CHECK(x) do{if((x)!=0)std::abort();}while(false)
#define PGN_RELEASE_BUILD_ARCH image
/* NATIVE */
#undef PGN_RELEASE_BUILD_ARCH
#undef CHECK

QJsonObject admission(const QJsonObject& adapter){
    observed=cudaDeviceProp{};
    const auto cc=adapter.value("compute_capability").toString();
    observed.major=cc.section('.',0,0).toInt();
    observed.minor=cc.section('.',1,1).toInt();
    const auto hex=adapter.value("id").toString().mid(4).remove('-').toLatin1();
    const auto uuid=QByteArray::fromHex(hex);
    if(uuid.size()!=16)std::abort();
    std::memcpy(observed.uuid.bytes,uuid.data(),16);
    std::snprintf(observed.name,sizeof(observed.name),"%s",adapter.value("name").toString().toUtf8().constData());
    observed.totalGlobalMem=adapter.value("memory_total_bytes").toString().toULongLong();
    observed.sharedMemPerBlockOptin=adapter.value("shared").toInt(99024);
    observed.canMapHostMemory=adapter.value("mapped").toBool(true);
    observed.maxThreadsPerBlock=adapter.value("threads").toInt(512);
    image=86;
    if(printDeviceInfo()!=0)std::abort();
    const bool sm86=admitDevice()==0;
    image=120;
    const bool sm120=admitDevice()==0;
    return {{"sm86",sm86},{"sm120",sm120}};
}
QJsonObject light(const QJsonObject& value){
    const QString state=QDir::currentPath();
    const bool cardWorkersLive=false;
    struct IdleCardWorkers {
        QString rememberedAttached() const { return {}; }
        bool running(const QString&) const { return false; }
    } idleCardWorkers;
    const auto* cardWorkers=&idleCardWorkers;
    const auto pendingUpdateResume=std::make_shared<QJsonArray>(value.value("resume").toArray());
    // No independent card worker is active in these admission cases.
    constexpr bool cardWorkersLive=false;
    struct IdleCardWorkers {
        bool running(const QString&) const { return false; }
        QString rememberedAttached() const { std::abort(); }
    } idle;
    const auto* cardWorkers=&idle;
    QProcessEnvironment environment;
    QString profileGpu;
    QObject properties;
    auto* canvas=&properties;
    /* INITIAL */
    /* PICK */
    struct Device {QString deviceId;} adapter{profileGpu};
    const auto* device=&adapter;
    if(!profileGpu.isEmpty()){
        /* REGISTER */
    }
    QJsonArray buttons;
    for(const auto& item:value.value("devices").toArray()){
        const auto id=item.toObject().value("id").toString();
        if(pgn::ui::miningSourceManaged(canvas,id,false))buttons.append(id);
    }
    return {{"gpu",profileGpu},{"arch",environment.value("PGN_HORIZON_LIGHT_LOCAL_ARCH")},{"buttons",buttons}};
}
}
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);
    QFile file("facts.json");
    if(!file.open(QIODevice::ReadOnly)||file.size()>65536)return 2;
    const auto data=QJsonDocument::fromJson(file.readAll()).object();
    QJsonObject workers,lightModes;
    const auto cases=data.value("native").toObject();
    for(const auto& key:cases.keys())workers.insert(key,admission(cases.value(key).toObject()));
    const auto modes=data.value("light").toObject();
    for(const auto& key:modes.keys())lightModes.insert(key,light(modes.value(key).toObject()));
    QJsonObject pins;
    for(const auto& item:data.value("images").toArray()){
        const auto id=item.toString();
        pins.insert(id,primeGapReleaseArchitecture(id).value_or(0));
    }
    const QJsonObject out{{"source",primeGapSourceManifest()},{"pins",pins},{"admission",workers},{"light",lightModes},{"order",QJsonArray::fromStringList(cases.keys())}};
    std::puts(QJsonDocument(out).toJson(QJsonDocument::Compact).constData());
}
