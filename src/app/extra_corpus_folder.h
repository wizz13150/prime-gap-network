#pragma once

#include "app/horizon_home.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QObject>
#include <QStorageInfo>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <optional>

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

// The folder of the extra corpus as its disk answers. A disk at full work, or a drive that left, can take many seconds:
// it is asked away from the window (Alex, 26 Dec 2026: Horizon stood still for up to 48 s).
class CorpusFolder final : public QObject {
public:
 CorpusFolder(QObject* parent,std::function<void()> read):QObject(parent){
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
