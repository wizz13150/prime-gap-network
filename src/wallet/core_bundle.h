#pragma once
#include "update/code_file_digest.h"
#include "wallet/core_bundle_template.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

namespace pgn::wallet {
struct CoreBundle { QJsonObject deployment; QString error; };

enum class CoreBundleCheck {
    // Hash every Core file against its manifest. Required before Core runs.
    Fingerprints,
    // Check the manifest, paths and sizes only, without reading file contents.
    // For showing which Core is installed; never a reason to start it.
    LayoutForDisplayOnly,
};

// A release supplies executables only. User data and wallet selection belong
// to the explicit setup workflow, never to this portable bundle.
inline CoreBundle readCoreBundle(const QString& applicationRoot, const QString& chain,
                                 CoreBundleCheck check = CoreBundleCheck::Fingerprints) {
    const auto reject=[](const QString& error){return CoreBundle{{},error};};
    const auto directory=QFileInfo(applicationRoot+"/Core").canonicalFilePath();
    QFile manifest(applicationRoot+"/Core/core-template.json");
    if(directory.isEmpty()||!manifest.open(QIODevice::ReadOnly)||manifest.size()>CoreBundleTemplateLimit)
        return reject("The verified PGN Core bundle is unavailable.");
    const auto bundle=parseCoreBundleTemplate(manifest.read(CoreBundleTemplateLimit+1));manifest.close();
    const auto deployment=bundle.value("deployment").toObject();
    if(deployment.value("product")!="PGN Core"||deployment.value("chain")!=chain||
       (chain!="main"&&chain!="test")||
       (deployment.value("frontend")!="daemon"&&deployment.value("frontend")!="qt"))
        return reject("PGN Core bundle or selected network is invalid.");
    for(const auto* key:{"data_directory","approved_data_directory","wallet","create_wallet","rpc_password","rpc_user"})
        if(deployment.contains(key))return reject("A portable Core bundle must not contain wallet or user data settings.");
    static const QRegularExpression digest("^[0-9a-fA-F]{64}$"),name("^[A-Za-z0-9][A-Za-z0-9_.+-]{0,127}$");
    if(!digest.match(deployment.value("genesis_hash").toString()).hasMatch()||
       !digest.match(deployment.value("executable_sha256").toString()).hasMatch())
        return reject("Core bundle fingerprints are missing or malformed.");
    const auto rpc=deployment.value("rpc_port").toInt(),peer=deployment.value("peer_port").toInt();
    if(rpc<1024||rpc>65535||peer<1024||peer>65535||rpc==peer)
        return reject("Core bundle requires separate RPC and peer ports.");
    const auto executableName=deployment.value("executable").toString();
    if(!name.match(executableName).hasMatch())return reject("Core executable must be a file inside the bundle.");
    const auto files=bundle.value("files").toArray();
    if(files.isEmpty()||files.size()>64)return reject("Core bundle file manifest is missing or exceeds its bound.");
    QSet<QString> seen;QString executable;qint64 total=0;
    for(const auto& value:files){
        const auto entry=value.toObject();const auto fileName=entry.value("path").toString();
        const auto expected=entry.value("sha256").toString();const auto size=entry.value("bytes").toInteger(-1);
        const auto key=fileName.toCaseFolded();
        if(!name.match(fileName).hasMatch()||fileName=="core-template.json"||seen.contains(key)||
           !digest.match(expected).hasMatch()||size<=0||size>134217728||total>268435456-size)
            return reject("Core bundle contains an invalid or oversized file entry.");
        seen.insert(key);total+=size;
        const QFileInfo info(QDir(directory).filePath(fileName));
        const auto path=info.canonicalFilePath();
        if(!info.isFile()||path.isEmpty()||QFileInfo(path).absolutePath().compare(directory,Qt::CaseInsensitive)!=0||info.size()!=size)
            return reject("Core bundle file is missing, changed or outside the bundle.");
        if(check==CoreBundleCheck::Fingerprints){
            const auto digest=update::codeFileSha256(path,size,size);
            if(!digest)return reject("Core bundle changed or could not be checked.");
            if(QString::fromLatin1(digest->toHex()).compare(expected,Qt::CaseInsensitive)!=0)
                return reject("Core bundle fingerprint mismatch; setup has not changed wallet data.");
        }
        if(fileName==executableName){
            if(expected.compare(deployment.value("executable_sha256").toString(),Qt::CaseInsensitive)!=0)
                return reject("Core executable fingerprint disagrees with its file manifest.");
            executable=path;
        }
    }
    if(executable.isEmpty())return reject("Core executable is absent from the verified file manifest.");
    auto selected=deployment;selected.insert("executable",executable);
    return {selected,{}};
}
}
