#pragma once
#include "wallet/core_bundle.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QRegularExpression>

namespace pgn::wallet {
// Windows Firewall allows a program by its path. Every Horizon update installs PGN Core in a new cohort folder,
// so Windows asked again after each update (ALEX, 19 Dec 2026: 128 firewall rules for pgn-core.exe, one pair per
// cohort; Alex: once per installation is fine, once per update is not). The peer-port rule of the Diagnostics
// button (windows_firewall_peer_rule.h) lets the traffic in but does not stop that question.
// The Core now runs from one fixed copy of the verified bundle, kept beside its profile: <runtime>/program/Core.
// The copy is replaced only when the bundle changes, and it is used only after readCoreBundle has checked every
// fingerprint of the copy itself. On any failure the cohort bundle is used as before: one more firewall
// question, never a Core that cannot start. Called with the profile's wallet-owned.lock held, off the GUI thread.
// mayReplace: the caller rebinds the profile in this same pass (new launch allowed, nothing pending, previous
// owner stopped). Without it the copy is never rewritten: bytes changed under a pinned fingerprint would stop the
// Core (Fable audit, 19 Dec). It is then used only when it already holds this very bundle.
// The folder that holds the copy. <runtime> carries the chain's genesis, so a chain reset would name a new path
// and Windows would ask once more (Alex, 21 Dec 2026: never again). The first copy ever made for this network
// therefore stays the only one: a new chain finds it in the older chain's folder and refreshes it there.
inline QString stableCoreProgramPlace(const QString& runtime){
    static const QRegularExpression chainFolder("^[0-9a-f]{64}$");
    const auto holds=[](const QString& place){return QFileInfo::exists(place+"/program/Core/core-template.json");};
    const QFileInfo own(runtime);
    if(holds(runtime)||!chainFolder.match(own.fileName()).hasMatch())return runtime;
    const QDir family(own.absolutePath());
    for(const auto& name:family.entryList(QDir::Dirs|QDir::NoDotAndDotDot|QDir::NoSymLinks,QDir::Name))
        if(chainFolder.match(name).hasMatch()&&holds(family.filePath(name)))return family.filePath(name);
    return runtime;
}
inline QString stableCoreProgramRoot(const QString& bundleRoot,const QString& runtime,const QString& chain,bool mayReplace=true){
#ifndef Q_OS_WIN
    Q_UNUSED(runtime);Q_UNUSED(chain);
    return bundleRoot;
#else
    if(runtime.isEmpty())return bundleRoot;
    const auto manifest=[](const QString& root){
        QFile file(root+"/Core/core-template.json");
        if(!file.open(QIODevice::ReadOnly)||file.size()>CoreBundleTemplateLimit)return QByteArray{};
        return file.read(CoreBundleTemplateLimit+1);
    };
    const auto wanted=manifest(bundleRoot);
    if(wanted.isEmpty())return bundleRoot;
    const auto place=stableCoreProgramPlace(runtime);
    const auto stable=QDir(place).filePath("program");
    // The same manifest and every fingerprint of the copy: the bundle it came from has nothing to add. Reading it too
    // cost 2 s at each opening of an older computer (WIZZ, 26 Dec 2026).
    if(manifest(stable)==wanted&&readCoreBundle(stable,chain).error.isEmpty())return stable;
    if(!mayReplace||!readCoreBundle(bundleRoot,chain).error.isEmpty())return bundleRoot;
    // Build the new copy beside the old one, check it whole, then swap the folders.
    const auto fresh=QDir(place).filePath("program.new"),old=QDir(place).filePath("program.old");
    QDir(fresh).removeRecursively();QDir(old).removeRecursively();
    const auto abandon=[&]{QDir(fresh).removeRecursively();return bundleRoot;};
    if(!QDir().mkpath(fresh+"/Core"))return abandon();
    static const QRegularExpression name("^[A-Za-z0-9][A-Za-z0-9_.+-]{0,127}$");
    const auto files=parseCoreBundleTemplate(wanted).value("files").toArray();
    if(files.isEmpty()||files.size()>64)return abandon();
    for(const auto& value:files){
        const auto file=value.toObject().value("path").toString();
        if(!name.match(file).hasMatch()||file=="core-template.json"||
           !QFile::copy(bundleRoot+"/Core/"+file,fresh+"/Core/"+file))return abandon();
    }
    QFile written(fresh+"/Core/core-template.json");
    if(!written.open(QIODevice::WriteOnly)||written.write(wanted)!=wanted.size()||!written.flush())return abandon();
    written.close();
    if(!readCoreBundle(fresh,chain).error.isEmpty())return abandon();
    // A Core still running from the old copy keeps its folder locked: the rename fails and the cohort is used.
    if(QFileInfo::exists(stable)&&!QDir().rename(stable,old))return abandon();
    if(!QDir().rename(fresh,stable)){
        if(QFileInfo::exists(old))QDir().rename(old,stable);
        return abandon();
    }
    QDir(old).removeRecursively();
    return readCoreBundle(stable,chain).error.isEmpty()?stable:bundleRoot;
#endif
}
}
