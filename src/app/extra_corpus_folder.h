#pragma once

#include "app/horizon_home.h"
#include "app/horizon_recovery_state.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QObject>
#include <QStorageInfo>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <system_error>

namespace pgn::app {

// The free space of the disk a folder is on, or will be on.
inline std::optional<std::uint64_t> freeSpaceFor(QString folder){
 while(!folder.isEmpty()&&!QFileInfo::exists(folder)){
  const auto up=QFileInfo(folder).absolutePath();
  if(up==folder)return {};
  folder=up;
 }
 const QStorageInfo disk(folder);
 if(!disk.isValid()||!disk.isReady())return {};
 return std::uint64_t(std::max<qint64>(0,disk.bytesAvailable()));
}

// A small file of the moment, replaced whole for its reader and never forced onto the disk: written every second from the
// window with QSaveFile, it stood Horizon still for 1 to 3 s when the disk was busy (Wizz, 26 Dec 2026).
inline bool replaceFile(const QString& path,const QByteArray& bytes){
 const auto fresh=path+".new";
 {
  QFile out(fresh);
  if(!out.open(QIODevice::WriteOnly)||out.write(bytes)!=bytes.size()||!out.flush())return false;
 }
 std::error_code failed;
 std::filesystem::rename(fresh.toStdU16String(),path.toStdU16String(),failed);
 return !failed;
}

inline constexpr qint64 RecoveryStateBytes=64*1024*1024; // some 90,000 tickets, as in extra_corpus_runtime.py

// The state the extra corpus service writes, several megabytes: read and decoded away from the window, when it changed.
class RecoveryStateFile final : public QObject {
public:
 struct Contents {
  QString path;
  QDateTime modified;
  qint64 size{-1};
  bool fresh{}; // read now, and an object
  ui::RecoveryState state;
  RecoveryReservations reservations;
  std::optional<std::uint64_t> lists,audited; // what a linked computer is told
 };
 RecoveryStateFile(QObject* parent,std::function<void(Contents&)> read):QObject(parent){
  m_reading.setObjectName("pgn-local-corpus-state"); // what the diagnostics name when the window waits
  connect(&m_reading,&QFutureWatcherBase::finished,this,[this,read=std::move(read)]{
   m_asked=false;
   const auto contents=m_reading.result();
   if(!contents->fresh||contents->path!=m_path)return;
   m_modified=contents->modified;
   m_size=contents->size;
   read(*contents);
  });
 }
 void look(const QString& path){
  if(path!=m_path){m_path=path;m_modified={};m_size=-1;}
  if(m_asked||path.isEmpty())return;
  m_asked=true;
  m_reading.setFuture(QtConcurrent::run([path,modified=m_modified,size=m_size]{return load(path,modified,size);}));
 }
private:
 static std::shared_ptr<Contents> load(const QString& path,const QDateTime& modified,qint64 size){
  const auto contents=std::make_shared<Contents>();
  const QFileInfo file(path);
  contents->path=path;
  contents->modified=file.lastModified();
  contents->size=file.size();
  if(!file.isFile()||contents->size>RecoveryStateBytes||(contents->modified==modified&&contents->size==size))return contents;
  QByteArray bytes;
  if(QFile source(path);source.open(QIODevice::ReadOnly))bytes=source.read(RecoveryStateBytes+1); // closed at once: the service replaces it
  const auto json=QJsonDocument::fromJson(bytes);
  if(!json.isObject())return contents;
  contents->state=readRecoveryState(json.object(),&contents->reservations);
  if(const auto& tickets=contents->state.tickets){
   contents->audited=tickets->size();
   contents->lists=std::ranges::count_if(*tickets,[](const auto& ticket){return ticket.local.value_or(false);});
  }
  contents->fresh=true;
  return contents;
 }
 QFutureWatcher<std::shared_ptr<Contents>> m_reading;
 QString m_path;
 QDateTime m_modified;
 qint64 m_size{-1};
 bool m_asked{};
};

// The folder of the extra corpus as its disk answers. A disk at full work, or a drive that left, can take many seconds:
// it is asked away from the window (Alex, 26 Dec 2026: Horizon stood still for up to 48 s).
class CorpusFolder final : public QObject {
public:
 CorpusFolder(QObject* parent,std::function<void()> read):QObject(parent){
  m_reading.setObjectName("pgn-local-corpus-folder");
  connect(&m_reading,&QFutureWatcherBase::finished,this,[this,read=std::move(read)]{
   m_asked=false;
   m_facts=m_reading.result();
   m_age.start();
   read();
  });
 }
 // Nothing until this very folder has been read once.
 struct Facts {QString folder,problem;std::optional<std::uint64_t> free;};
 std::optional<Facts> look(const QString& folder){
  const bool known=m_age.isValid()&&m_facts.folder==folder;
  if(!m_asked&&(!known||m_age.hasExpired(5000))){
   m_asked=true; // until the answer is read: a new question would drop one that has just come
   m_reading.setFuture(QtConcurrent::run([folder]{return Facts{folder,validateExtraCorpusDirectory(folder),freeSpaceFor(folder)};}));
  }
  return known?std::optional(m_facts):std::nullopt;
 }
private:
 QFutureWatcher<Facts> m_reading;
 Facts m_facts;
 QElapsedTimer m_age;
 bool m_asked{};
};

}
