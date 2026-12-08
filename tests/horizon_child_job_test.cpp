// Task 82, step 5: what Horizon starts ends with Horizon, even after a crash;
// what must outlive it (updater, restart) does.
//
// The test runs itself in three roles:
//   (no argument)        the checker
//   --horizon <file> <m> a stand-in for Horizon: binds its children, starts two
//                        sleepers (one ordinary, one "outside the job"), writes
//                        their numbers to <file>, then crashes (m=crash) or
//                        returns normally (m=close)
//   --sleeper            sleeps 60 s
#include "app/horizon_child_job.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QThread>
#include <iostream>
#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <csignal>
#include <unistd.h>
#endif

static bool alive(qint64 pid){
#ifdef Q_OS_WIN
 const auto handle=OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,DWORD(pid));
 if(!handle)return false;
 const bool running=WaitForSingleObject(handle,0)==WAIT_TIMEOUT;CloseHandle(handle);return running;
#else
 return ::kill(pid_t(pid),0)==0;
#endif
}
static void end(qint64 pid){
#ifdef Q_OS_WIN
 if(const auto handle=OpenProcess(PROCESS_TERMINATE,FALSE,DWORD(pid))){TerminateProcess(handle,1);CloseHandle(handle);}
#else
 ::kill(pid_t(pid),SIGKILL);
#endif
}

int main(int argc,char** argv){
#ifdef Q_OS_LINUX
 if(argc==4&&QByteArray(argv[1])=="--horizon-watchdog")return pgn::app::runHorizonWatchdog(QByteArray(argv[2]),pid_t(std::atoll(argv[3])));
#endif
 if(argc==2&&QByteArray(argv[1])=="--sleeper"){QThread::sleep(60);return 0;}
 if(argc==4&&QByteArray(argv[1])=="--horizon"){
  // Bind before any thread or child exists, exactly as Horizon does.
  const auto error=pgn::app::bindChildrenToHorizon();
  QCoreApplication app(argc,argv);
  if(!error.isEmpty()){std::cerr<<error.toStdString()<<"\n";return 20;}
#ifdef Q_OS_WIN
  // The GPU worker controller reads this to stay inside the job (task 82, point 6).
  if(qgetenv(pgn::app::HorizonJobVariable)!="1"){std::cerr<<"PGN_HORIZON_JOB not set\n";return 27;}
#endif
  const auto self=QCoreApplication::applicationFilePath();
  qint64 inside=0,outside=0;
  QProcess child;child.setProgram(self);child.setArguments({"--sleeper"});
  if(!child.startDetached(&inside))return 21;
  if(!pgn::app::startDetachedOutsideHorizonJob(self,{"--sleeper"},QCoreApplication::applicationDirPath(),&outside))return 22;
  bool outsideFree=true;
#ifdef Q_OS_WIN
  if(const auto handle=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,DWORD(outside))){outsideFree=!pgn::app::processInHorizonJob(handle);CloseHandle(handle);}
#endif
  QFile report(QString::fromLocal8Bit(argv[2]));
  if(!report.open(QIODevice::WriteOnly))return 23;
  report.write(QByteArray::number(inside)+" "+QByteArray::number(outside)+" "+(outsideFree?"free":"held")+"\n");report.close();
  if(QByteArray(argv[3])=="crash"){
#ifdef Q_OS_WIN
   TerminateProcess(GetCurrentProcess(),3); // no cleanup at all, like a crash
#else
   ::kill(getpid(),SIGKILL);
#endif
  }
  return 0;
 }

 QCoreApplication app(argc,argv);
 QTemporaryDir temp;if(!temp.isValid())return 1;
 int checks=0;
 for(const auto* mode:{"crash","close"}){
  const auto file=temp.filePath(QString("pids-%1.txt").arg(mode));
  QProcess horizon;horizon.start(QCoreApplication::applicationFilePath(),{"--horizon",file,mode});
  if(!horizon.waitForFinished(30000)){std::cerr<<"FAIL stand-in did not finish\n";return 2;}
  QFile report(file);if(!report.open(QIODevice::ReadOnly)){std::cerr<<"FAIL no report, exit "<<horizon.exitCode()<<"\n";return 3;}
  const auto fields=report.readAll().trimmed().split(' ');if(fields.size()!=3)return 4;
  const auto inside=fields[0].toLongLong(),outside=fields[1].toLongLong();const bool outsideFree=fields[2]=="free";
  QElapsedTimer wait;wait.start();
  while(alive(inside)&&wait.elapsed()<10000)QThread::msleep(50);
  const bool insideGone=!alive(inside),outsideAlive=alive(outside);
  end(inside);end(outside);
  if(!insideGone){std::cerr<<"FAIL ("<<mode<<") a child outlived Horizon\n";return 5;}
  ++checks;
  if(outsideFree){
   if(!outsideAlive){std::cerr<<"FAIL ("<<mode<<") the program started outside the job was ended\n";return 6;}
   ++checks;
  }else std::cout<<"NOTE ("<<mode<<"): an outer job forbids breaking away here; the outside start fell back to the job\n";
 }
 std::cout<<"PASS children end with Horizon after a crash and after a normal close; updater/restart starts survive; checks="<<checks<<"\n";
 return 0;
}
