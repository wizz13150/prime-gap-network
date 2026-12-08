#pragma once
// Task 82, step 5: nothing that Horizon started keeps running once Horizon is
// gone, whether it closed normally or crashed.
//
// Windows: Horizon puts itself in a Job Object with KILL_ON_JOB_CLOSE. Every
// program it starts (node, miners, engine host, GPU workers, Python helpers
// and their own children) is in the job automatically. The job's only handle
// belongs to Horizon, so when Horizon's process ends for any reason, Windows
// ends all of them. A normal close still stops the node and the miners
// gracefully first; the job only removes what is left.
// The updater and a Horizon restart must outlive this process: they are
// started outside the job (startDetachedOutsideHorizonJob).
//
// Linux: Horizon marks its environment (inherited by everything it starts,
// detached or not) and starts a tiny watchdog, the same executable with
// --horizon-watchdog, which the kernel signals when Horizon dies
// (PR_SET_PDEATHSIG). The watchdog then ends every process that carries
// Horizon's owner mark in its environment.
#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QString>
#include <QStringList>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(Q_OS_LINUX)
#include <QDirIterator>
#include <QFile>
#include <csignal>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <sys/prctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace pgn::app {

inline constexpr auto HorizonOwnerVariable="PGN_HORIZON_OWNER";
inline constexpr auto HorizonJobVariable="PGN_HORIZON_JOB";

#ifdef Q_OS_WIN
inline HANDLE& horizonChildJob(){static HANDLE job=nullptr;return job;}
// Returns an empty text on success. Called once, early, before any child.
inline QString bindChildrenToHorizon(){
 if(horizonChildJob())return {};
 HANDLE job=CreateJobObjectW(nullptr,nullptr);
 if(!job)return QString("Cannot create the Horizon job (Windows error %1)").arg(GetLastError());
 JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
 // BREAKAWAY_OK lets the updater and a restart leave the job on purpose.
 // HorizonJobVariable tells the GPU worker controller (pgn_detached_worker.py)
 // to stay inside, so the GPU stops at once when Horizon closes or crashes.
 qunsetenv(HorizonJobVariable);
 limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE|JOB_OBJECT_LIMIT_BREAKAWAY_OK;
 if(!SetInformationJobObject(job,JobObjectExtendedLimitInformation,&limits,sizeof(limits))){
  const auto error=GetLastError();CloseHandle(job);return QString("Cannot configure the Horizon job (Windows error %1)").arg(error);
 }
 if(!AssignProcessToJobObject(job,GetCurrentProcess())){
  // Windows 7 refuses nested jobs; Horizon then runs as before.
  const auto error=GetLastError();CloseHandle(job);return QString("Cannot join the Horizon job (Windows error %1)").arg(error);
 }
 horizonChildJob()=job; // never closed: the handle dies with this process
 qputenv(HorizonJobVariable,"1"); // inherited by everything started from now on
 return {};
}
inline bool processInHorizonJob(HANDLE process){
 BOOL inside=FALSE;
 return horizonChildJob()&&IsProcessInJob(process,horizonChildJob(),&inside)&&inside;
}
#elif defined(Q_OS_LINUX)
// Start time of a process in clock ticks since boot (field 22 of /proc/pid/stat).
inline QByteArray linuxProcessStart(pid_t pid){
 QFile stat(QString("/proc/%1/stat").arg(pid));
 if(!stat.open(QIODevice::ReadOnly))return {};
 const auto line=stat.readAll();const auto close=line.lastIndexOf(')');
 if(close<0)return {};
 const auto fields=line.mid(close+2).split(' ');
 return fields.size()>19?fields.at(19):QByteArray{};
}
inline QByteArray horizonOwnerMark(pid_t pid){return QByteArray::number(pid)+":"+linuxProcessStart(pid);}
// Ends every process (other than the caller) whose environment carries the
// owner mark. Used by the watchdog after Horizon died.
inline int endMarkedProcesses(const QByteArray& mark,int graceMs=5000){
 const auto needle=QByteArray(HorizonOwnerVariable)+"="+mark;
 const auto scan=[&]{
  QList<pid_t> found;
  DIR* proc=opendir("/proc");if(!proc)return found;
  while(auto* entry=readdir(proc)){
   char* end=nullptr;const long pid=std::strtol(entry->d_name,&end,10);
   if(!end||*end||pid<=1||pid==getpid())continue;
   QFile environ(QString("/proc/%1/environ").arg(pid));
   if(!environ.open(QIODevice::ReadOnly))continue;
   const auto bytes=environ.read(1<<20);
   for(const auto& item:bytes.split('\0'))if(item==needle){found.append(pid_t(pid));break;}
  }
  closedir(proc);return found;
 };
 auto targets=scan();
 for(const auto pid:targets)::kill(pid,SIGTERM);
 for(int waited=0;waited<graceMs&&!targets.isEmpty();waited+=100){
  usleep(100000);
  QList<pid_t> alive;for(const auto pid:targets)if(::kill(pid,0)==0)alive.append(pid);
  targets=alive;
 }
 for(const auto pid:scan())::kill(pid,SIGKILL);
 return int(targets.size());
}
// Runs before QApplication when argv[1] is --horizon-watchdog <mark>.
inline int runHorizonWatchdog(const QByteArray& mark,pid_t parent){
 prctl(PR_SET_PDEATHSIG,SIGUSR1);
 sigset_t wanted;sigemptyset(&wanted);sigaddset(&wanted,SIGUSR1);sigaddset(&wanted,SIGTERM);
 sigprocmask(SIG_BLOCK,&wanted,nullptr);
 // The parent may already be gone before PR_SET_PDEATHSIG took effect.
 if(getppid()==parent){int signal=0;sigwait(&wanted,&signal);}
 endMarkedProcesses(mark);
 return 0;
}
inline pid_t& horizonWatchdogPid(){static pid_t pid=0;return pid;}
// Called once, early, while Horizon is still single-threaded.
inline QString bindChildrenToHorizon(const char* argv0=nullptr){
 if(horizonWatchdogPid())return {};
 // No PR_SET_CHILD_SUBREAPER: detached grandchildren would become zombies of
 // Horizon and still answer kill(pid,0) after they exit.
 const auto mark=horizonOwnerMark(getpid());
 if(mark.endsWith(':'))return QStringLiteral("Cannot read Horizon's own process identity");
 setenv(HorizonOwnerVariable,mark.constData(),1);
 char self[4096];const auto length=readlink("/proc/self/exe",self,sizeof(self)-1);
 if(length<=0)return QStringLiteral("Cannot find Horizon's own program for the watchdog");
 self[length]='\0';
 // Everything is prepared before fork(): the child only calls execl.
 const auto parentText=QByteArray::number(qint64(getpid()));
 const auto child=fork();
 if(child<0)return QStringLiteral("Cannot start the Horizon watchdog");
 if(child==0){
  execl(self,self,"--horizon-watchdog",mark.constData(),parentText.constData(),static_cast<char*>(nullptr));
  _exit(127);
 }
 (void)argv0;
 horizonWatchdogPid()=child;
 return {};
}
#else
inline QString bindChildrenToHorizon(){return QStringLiteral("Child process binding is not available on this system");}
#endif

// Starts a program that must outlive Horizon (the updater, a restart).
inline bool startDetachedOutsideHorizonJob(const QString& program,const QStringList& arguments,const QString& directory,qint64* pid=nullptr){
 QProcess process;process.setProgram(program);process.setArguments(arguments);process.setWorkingDirectory(directory);
#ifdef Q_OS_WIN
 process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* a){a->flags|=CREATE_BREAKAWAY_FROM_JOB;});
 if(process.startDetached(pid))return true;
 // An outer job (not Horizon's) may forbid breaking away; start normally then.
 process.setCreateProcessArgumentsModifier({});
#elif defined(Q_OS_LINUX)
 // Not marked: the watchdog leaves it alone.
 auto environment=QProcessEnvironment::systemEnvironment();environment.remove(HorizonOwnerVariable);
 process.setProcessEnvironment(environment);
#endif
 return process.startDetached(pid);
}

}
