#pragma once
// The Explorer at opening (Alex, 24 Dec 2026: what was there before closing is there again at once). A node needs one to
// three minutes to answer after a start. Until then the Explorer shows the last answers it was given: the list of the newest
// blocks, the counters above it, the newest block and the addresses of its miners. The rewards come from their own file
// (RewardStore). This page only repeats what the node said: its next answer replaces all of it.
#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QString>

namespace pgn::ui {
struct KeptExplorer {
    static constexpr qint64 MostBytes=8*1024*1024;
    QJsonObject snapshot,block;QHash<QString,QString> addresses;qint64 seenAt{};
    static QString file(const QString& directory,const QString& genesis){return QDir(directory).filePath(genesis.left(16)+"-explorer.json");}
    // Nothing when the file is missing, damaged or of another chain.
    static KeptExplorer read(const QString& directory,const QString& genesis){
        QFile in(file(directory,genesis));if(directory.isEmpty()||genesis.size()!=64||in.size()<=0||in.size()>MostBytes||!in.open(QIODevice::ReadOnly))return {};
        const auto page=QJsonDocument::fromJson(in.readAll()).object();KeptExplorer kept;
        if(page.value("schema")!="PGN_LAST_EXPLORER_V1"||page.value("genesis")!=genesis||page.value("snapshot").toObject().value("genesis")!=genesis)return {};
        kept.snapshot=page.value("snapshot").toObject();kept.block=page.value("block").toObject();kept.seenAt=page.value("seen_at").toInteger();
        const auto names=page.value("addresses").toObject();for(auto it=names.begin();it!=names.end();++it)kept.addresses.insert(it.key(),it.value().toString());
        return kept;
    }
    // Waits for the disk: called beside the interface, but for the last time, when Horizon closes.
    bool write(const QString& directory,const QString& genesis)const{
        QJsonObject names;for(auto it=addresses.cbegin();it!=addresses.cend();++it)names.insert(it.key(),it.value());
        const auto bytes=QJsonDocument(QJsonObject{{"schema","PGN_LAST_EXPLORER_V1"},{"genesis",genesis},{"seen_at",seenAt},{"snapshot",snapshot},{"block",block},{"addresses",names}}).toJson(QJsonDocument::Compact);
        if(directory.isEmpty()||genesis.size()!=64||bytes.size()>MostBytes||!QDir().mkpath(directory))return false;
        QSaveFile out(file(directory,genesis));return out.open(QIODevice::WriteOnly)&&out.write(bytes)==bytes.size()&&out.commit();
    }
};
}
