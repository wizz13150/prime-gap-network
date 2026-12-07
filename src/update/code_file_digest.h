#pragma once
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QIODevice>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QString>
#include <QThread>
#include <atomic>
#include <limits>
#include <optional>
#ifdef Q_OS_WIN
#include <QLibrary>
#include <array>
#include <vector>
// The same declaration as <windows.h>, so that this widely included header
// does not pull the whole Windows API (and its macros) into every user.
extern "C" __declspec(dllimport) unsigned int __stdcall GetSystemDirectoryW(wchar_t* buffer,unsigned int size);
#endif

namespace pgn::update {
#ifdef Q_OS_WIN
namespace digest_detail {
// Load only the Windows system implementation (CNG, bcrypt.dll from the system
// directory). Each call owns its hash state; the immutable algorithm provider
// is shared across background jobs.
struct WindowsSha256 {
 using Handle=void*;using Status=long;
 using Open=Status(__stdcall*)(Handle*,const wchar_t*,const wchar_t*,unsigned long);
 using Property=Status(__stdcall*)(Handle,const wchar_t*,unsigned char*,unsigned long,unsigned long*,unsigned long);
 using Create=Status(__stdcall*)(Handle,Handle*,unsigned char*,unsigned long,unsigned char*,unsigned long,unsigned long);
 using Data=Status(__stdcall*)(Handle,unsigned char*,unsigned long,unsigned long);
 using Finish=Status(__stdcall*)(Handle,unsigned char*,unsigned long,unsigned long);
 using Destroy=Status(__stdcall*)(Handle);
 using Close=Status(__stdcall*)(Handle,unsigned long);
 QLibrary library;Handle algorithm{};unsigned long objectLength{};bool ready{};
 Open open{};Property property{};Create create{};Data data{};Finish finish{};Destroy destroy{};Close close{};
 WindowsSha256(){
  wchar_t directory[261]{};const auto size=GetSystemDirectoryW(directory,260);
  if(!size||size>=260)return;
  library.setFileName(QString::fromWCharArray(directory,int(size))+"/bcrypt.dll");
  if(!library.load())return;
  open=reinterpret_cast<Open>(library.resolve("BCryptOpenAlgorithmProvider"));
  property=reinterpret_cast<Property>(library.resolve("BCryptGetProperty"));
  create=reinterpret_cast<Create>(library.resolve("BCryptCreateHash"));
  data=reinterpret_cast<Data>(library.resolve("BCryptHashData"));
  finish=reinterpret_cast<Finish>(library.resolve("BCryptFinishHash"));
  destroy=reinterpret_cast<Destroy>(library.resolve("BCryptDestroyHash"));
  close=reinterpret_cast<Close>(library.resolve("BCryptCloseAlgorithmProvider"));
  if(!open||!property||!create||!data||!finish||!destroy||!close)return;
  if(open(&algorithm,L"SHA256",nullptr,0)<0){algorithm=nullptr;return;}
  unsigned long received{};
  ready=property(algorithm,L"ObjectLength",reinterpret_cast<unsigned char*>(&objectLength),sizeof(objectLength),&received,0)>=0
    &&received==sizeof(objectLength)&&objectLength>0&&objectLength<=1024*1024;
 }
 ~WindowsSha256(){if(algorithm&&close)close(algorithm,0);}
 WindowsSha256(const WindowsSha256&)=delete;WindowsSha256& operator=(const WindowsSha256&)=delete;
};
}
#endif

// Counters that let tests prove where hashing happens. They never influence a
// verification result.
struct CodeFileDigestStatistics {
 std::atomic<qint64> hashedBytes{0};
 std::atomic<qint64> uiThreadBytes{0};
 std::atomic<qint64> reusedVerifications{0};
};
inline CodeFileDigestStatistics& codeFileDigestStatistics(){static CodeFileDigestStatistics statistics;return statistics;}

namespace digest_detail {
inline bool onUiThread(){
 const auto* application=QCoreApplication::instance();
 return application&&QThread::currentThread()==application->thread();
}
inline void count(qint64 bytes){
 auto& statistics=codeFileDigestStatistics();statistics.hashedBytes+=bytes;
 if(onUiThread())statistics.uiThreadBytes+=bytes;
}
}

// Exact SHA-256 over the remaining readable bytes. I/O/provider failure, or
// more than maximumBytes of input, never produces an accepted digest. Memory
// stays bounded (one 1 MiB buffer) independently of the file size.
inline std::optional<QByteArray> codeFileSha256(QIODevice& file,qint64 maximumBytes=std::numeric_limits<qint64>::max()){
 if(!file.isOpen()||!file.isReadable()||maximumBytes<0)return {};
 QByteArray buffer(1024*1024,'\0');qint64 total=0;
#ifdef Q_OS_WIN
 static const digest_detail::WindowsSha256 api;
 if(!api.ready)return {};
 using Handle=digest_detail::WindowsSha256::Handle;
 std::vector<unsigned char> object(api.objectLength);Handle handle{};
 if(api.create(api.algorithm,&handle,object.data(),api.objectLength,nullptr,0,0)<0)return {};
 struct Guard{Handle handle;digest_detail::WindowsSha256::Destroy destroy;~Guard(){destroy(handle);}} guard{handle,api.destroy};
 for(;;){
  const auto count=file.read(buffer.data(),buffer.size());if(count<0)return {};if(!count)break;
  total+=count;digest_detail::count(count);if(total>maximumBytes)return {};
  if(api.data(handle,reinterpret_cast<unsigned char*>(buffer.data()),static_cast<unsigned long>(count),0)<0)return {};
 }
 std::array<unsigned char,32> digest{};
 if(api.finish(handle,digest.data(),static_cast<unsigned long>(digest.size()),0)<0)return {};
 return QByteArray(reinterpret_cast<const char*>(digest.data()),qsizetype(digest.size()));
#else
 QCryptographicHash hash(QCryptographicHash::Sha256);
 for(;;){
  const auto count=file.read(buffer.data(),buffer.size());if(count<0)return {};if(!count)break;
  total+=count;digest_detail::count(count);if(total>maximumBytes)return {};
  hash.addData(QByteArrayView(buffer.constData(),count));
 }
 return hash.result();
#endif
}

namespace digest_detail {
// What a file looked like when it was hashed. Any change of size or time
// (including the inode change time on Linux, which a user cannot set back)
// means the bytes must be read again.
struct FileStamp {
 qint64 size{-1},modified{},changed{};
 bool operator==(const FileStamp& other)const{return size==other.size&&modified==other.modified&&changed==other.changed;}
 bool operator!=(const FileStamp& other)const{return !(*this==other);}
};
inline std::optional<FileStamp> stamp(const QString& path){
 const QFileInfo info(path);
 if(!info.isFile())return {};
 return FileStamp{info.size(),info.lastModified().toMSecsSinceEpoch(),info.metadataChangeTime().toMSecsSinceEpoch()};
}
struct VerifiedFile {FileStamp stamp;QString sha256;};
struct VerifiedFiles {QMutex mutex;QHash<QString,VerifiedFile> files;};
inline VerifiedFiles& verifiedFiles(){static VerifiedFiles cache;return cache;}
inline QString cacheKey(const QString& path){
 const auto canonical=QFileInfo(path).canonicalFilePath();
#ifdef Q_OS_WIN
 return canonical.toCaseFolded();
#else
 return canonical;
#endif
}
}

// SHA-256 of one regular file, streamed and bounded. When expectedBytes is not
// negative the file must hold exactly that many bytes. The file must not change
// while it is read: its size and times are compared before and after.
inline std::optional<QByteArray> codeFileSha256(const QString& path,qint64 maximumBytes,qint64 expectedBytes=-1){
 const auto before=digest_detail::stamp(path);
 if(!before||before->size>maximumBytes||(expectedBytes>=0&&before->size!=expectedBytes))return {};
 QFile file(path);if(!file.open(QIODevice::ReadOnly))return {};
 auto digest=codeFileSha256(file,expectedBytes>=0?expectedBytes:maximumBytes);file.close();
 if(!digest||digest_detail::stamp(path)!=before)return {};
 return digest;
}

enum class CodeFileCheck {
 // Read and hash every byte now. Use before a program or library runs.
 Full,
 // Accept an earlier Full or Reuse verification of the same path, expected
 // digest, size and times without reading the bytes again. Any difference
 // falls back to a full read.
 ReuseVerified,
};

// True when the file at path has exactly the expected lowercase/uppercase hex
// SHA-256, at most maximumBytes (and exactly expectedBytes when given).
// Successful checks are remembered by canonical path, size and times so that
// ReuseVerified callers avoid re-reading unchanged files; failures forget them.
inline bool codeFileMatches(const QString& path,const QString& expectedSha256,qint64 maximumBytes,
        qint64 expectedBytes=-1,CodeFileCheck check=CodeFileCheck::Full){
 static const QRegularExpression hex("\\A[0-9a-fA-F]{64}\\z");
 if(!hex.match(expectedSha256).hasMatch())return false;
 const auto expected=expectedSha256.toLower();const auto key=digest_detail::cacheKey(path);
 if(key.isEmpty())return false;
 auto& cache=digest_detail::verifiedFiles();
 const auto before=digest_detail::stamp(path);
 if(!before||before->size>maximumBytes||(expectedBytes>=0&&before->size!=expectedBytes)){
  QMutexLocker lock(&cache.mutex);cache.files.remove(key);return false;
 }
 if(check==CodeFileCheck::ReuseVerified){
  QMutexLocker lock(&cache.mutex);const auto known=cache.files.constFind(key);
  if(known!=cache.files.cend()&&known->stamp==*before&&known->sha256==expected){
   ++codeFileDigestStatistics().reusedVerifications;return true;
  }
 }
 const auto digest=codeFileSha256(path,maximumBytes,before->size);
 const bool matched=digest&&QString::fromLatin1(digest->toHex())==expected;
 QMutexLocker lock(&cache.mutex);
 if(!matched){cache.files.remove(key);return false;}
 if(cache.files.size()>=1024)cache.files.clear();
 cache.files.insert(key,{*before,expected});
 return true;
}
}
