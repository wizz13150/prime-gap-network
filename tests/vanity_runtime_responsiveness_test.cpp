#include "ui/vanity_view.h"
#include "update/code_file_digest.h"
#include <QApplication>
#include <QCheckBox>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <algorithm>
#include <iostream>
#include <stdexcept>

// The address generator page verifies its generator (up to 64 MiB) and GPU
// module (up to 128 MiB) before running it. This test proves that the
// verification never runs on the UI thread, that typing a pattern does not
// re-read unchanged files, that starting a search re-reads them completely,
// and that a tampered generator never runs.

// Inert generator protocol: this same executable, padded to a large size. It
// logs every command it receives and never generates keys.
static int child(int argc,char** argv){
 const QString command=QString::fromLocal8Bit(argv[1]);
 QFile log(qEnvironmentVariable("PGN_RESPONSIVENESS_TEST_LOG"));
 if(log.open(QIODevice::Append))log.write(command.toUtf8()+"\n");
 QJsonObject reply;
 if(command=="--plan"&&argc>=5)reply={{"status","pattern_ready"},{"prefix",QString::fromLocal8Bit(argv[2])},{"suffix",QString::fromLocal8Bit(argv[4])},{"pattern_modes",QJsonArray{"prefix","suffix","both"}}};
 else if(command=="--cpu-inventory")reply={{"status","inventory"},{"packages",QJsonArray{QJsonObject{{"id","0"},{"mask","1"},{"logical",1}}}}};
 else reply={{"status","error"},{"error","Inert fixture refuses computation"}};
 std::cout<<QJsonDocument(reply).toJson(QJsonDocument::Compact).constData()<<"\n";return 0;
}

int main(int argc,char** argv){
 if(argc>1){QCoreApplication childApplication(argc,argv);return child(argc,argv);}
 if(!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))qputenv("QT_QPA_PLATFORM","offscreen");
 QApplication app(argc,argv);int checks=0;
 const auto require=[&](bool ok,const char* reason){++checks;if(!ok)throw std::runtime_error(reason);};
 try{
  QTemporaryDir fixture;require(fixture.isValid(),"Temporary fixture missing");const auto root=fixture.path();
#ifdef Q_OS_WIN
  const auto helperName=QStringLiteral("pgn-vanity-session.exe");
#else
  const auto helperName=QStringLiteral("pgn-vanity-session");
#endif
  const auto native=root+"/wallet/native-runtime/"+helperName,log=root+"/generator-commands.log";
  require(QDir().mkpath(QFileInfo(native).absolutePath())&&QDir().mkpath(root+"/data"),"Fixture paths unavailable");
  require(QFile::copy(QCoreApplication::applicationFilePath(),native),"Inert generator copy failed");
  {
   // Executables ignore bytes appended after their image: make hashing heavy.
   QFile padded(native);require(padded.open(QIODevice::Append),"Generator fixture not writable");
   QByteArray block(1024*1024,'\x5a');for(int index=0;index<48;++index){block[0]=char(index);require(padded.write(block)==block.size(),"Generator padding failed");}
  }
  QFile::setPermissions(native,QFile::permissions(native)|QFileDevice::ExeOwner|QFileDevice::ReadOwner|QFileDevice::WriteOwner);
  const auto helperBytes=QFileInfo(native).size();require(helperBytes>40LL*1024*1024&&helperBytes<=64LL*1024*1024,"Generator fixture size is outside the tested range");
  QString digest;{QFile image(native);require(image.open(QIODevice::ReadOnly),"Generator unreadable");QCryptographicHash hash(QCryptographicHash::Sha256);require(hash.addData(&image),"Generator hash failed");digest=QString::fromLatin1(hash.result().toHex());}
  QFile profile(root+"/data/vanity-runtime.json");require(profile.open(QIODevice::WriteOnly),"Profile unavailable");
  profile.write(QJsonDocument(QJsonObject{{"schema","pgn-vanity-runtime-1"},{"executable",native},{"sha256",digest}}).toJson());profile.close();
  qputenv("PGN_RESPONSIVENESS_TEST_LOG",log.toUtf8());
  const auto commands=[&]{QFile file(log);return file.open(QIODevice::ReadOnly)?QString::fromUtf8(file.readAll()):QString{};};

  // Longest pause of the UI thread's event loop while a phase runs.
  QElapsedTimer clock;qint64 last=0,worst=0;QTimer tick;tick.setTimerType(Qt::PreciseTimer);tick.setInterval(5);
  QObject::connect(&tick,&QTimer::timeout,[&]{const auto now=clock.elapsed();worst=std::max(worst,now-last);last=now;});
  const auto measure=[&]{worst=0;last=0;clock.start();tick.start();};
  const auto pause=[&]{tick.stop();worst=std::max(worst,clock.elapsed()-last);return worst;};
  const auto wait=[&](auto condition,const char* reason){
   QElapsedTimer limit;limit.start();
   while(!condition()&&limit.elapsed()<20000){app.processEvents(QEventLoop::AllEvents,10);QThread::msleep(2);}
   require(condition(),reason);
  };
  auto& statistics=pgn::update::codeFileDigestStatistics();const auto onUi=statistics.uiThreadBytes.load();

  // 1. Opening the page verifies the generator once, on a worker thread.
  // Building and first painting the page is measured apart: the pause limit
  // applies to the verification that follows it.
  auto hashed=statistics.hashedBytes.load();
  auto* view=pgn::ui::createVanityView(root,nullptr,root+"/vault",false);view->resize(1000,700);view->show();
  app.processEvents();measure();
  wait([&]{return view->findChild<QCheckBox*>("pgn-vanity-cpu-local-0")!=nullptr&&view->property("pgn_vanity_pattern_ready").toBool();},"Page did not open with a verified generator");
  std::cout<<"page open: longest event-loop pause "<<pause()<<" ms, "<<(statistics.hashedBytes.load()-hashed)/(1024*1024)<<" MiB hashed\n";
  require(statistics.hashedBytes.load()-hashed>=helperBytes,"The generator was not verified before it ran");
  require(statistics.uiThreadBytes.load()==onUi,"The generator was hashed on the UI thread");
  // Opening also lays out the device list and history (about 0.1 s offscreen),
  // so this bound is looser; the UI-thread byte counter above is the exact
  // proof that no hashing happened on this thread.
  require(worst<300,"The page froze while the generator was verified");
  view->findChild<QCheckBox*>("pgn-vanity-cpu-local-0")->setChecked(true);

  // 2. Typing a pattern reuses the verification of the unchanged generator.
  auto* prefix=view->findChild<QLineEdit*>("pgn-vanity-prefix");require(prefix,"Prefix field missing");
  hashed=statistics.hashedBytes.load();const auto reused=statistics.reusedVerifications.load();measure();
  for(const auto* text:{"A","Ab","Abc","Abcd","Abcde","Abcdef"}){
   prefix->setText(QString::fromLatin1(text));require(!view->property("pgn_vanity_pattern_ready").toBool(),"Pattern stayed ready after an edit");
   wait([&]{return view->property("pgn_vanity_pattern_ready").toBool();},"Pattern was not checked after typing");
  }
  std::cout<<"typing: longest event-loop pause "<<pause()<<" ms, "<<(statistics.hashedBytes.load()-hashed)/(1024*1024)<<" MiB hashed\n";
  require(statistics.hashedBytes.load()==hashed,"Typing re-read the unchanged generator");
  require(statistics.reusedVerifications.load()-reused>=6,"Typing did not use the verified generator record");
  require(statistics.uiThreadBytes.load()==onUi&&worst<150,"Typing froze the page");

  // 3. Starting a search re-reads the generator completely, without freezing,
  //    and only then runs it.
  auto* generate=view->findChild<QPushButton*>("pgn-vanity-generate");auto* status=view->findChild<QLabel*>("pgn-vanity-status");
  require(generate&&status&&generate->isEnabled(),"Search cannot start");
  hashed=statistics.hashedBytes.load();measure();generate->click();
  require(view->property("pgn_vanity_busy").toBool()&&status->text().startsWith("Checking"),"No checking state while the generator is verified");
  require(!commands().contains("--prepare"),"The search ran before its generator was verified");
  wait([&]{return !view->property("pgn_vanity_busy").toBool();},"Verified search did not settle");
  std::cout<<"search start: longest event-loop pause "<<pause()<<" ms, "<<(statistics.hashedBytes.load()-hashed)/(1024*1024)<<" MiB hashed\n";
  require(statistics.hashedBytes.load()-hashed>=helperBytes,"Starting a search did not re-read the generator");
  require(commands().contains("--prepare"),"The verified generator did not run");
  require(statistics.uiThreadBytes.load()==onUi&&worst<150,"Starting a search froze the page");

  // 4. A tampered generator (same size, modification time put back) never runs.
  const auto modified=QFileInfo(native).lastModified();QFile::remove(log);bool changed=false;
  for(int attempt=0;attempt<100&&!changed;++attempt){
   QFile image(native);
   if(image.open(QIODevice::ReadWrite)&&image.seek(helperBytes-4096)){const auto byte=image.read(1);changed=byte.size()==1&&image.seek(helperBytes-4096)&&image.write(QByteArray(1,char(byte[0]^0x33)))==1;image.setFileTime(modified,QFileDevice::FileModificationTime);}
   if(!changed)QThread::msleep(20);
  }
  require(changed&&QFileInfo(native).size()==helperBytes,"Generator fixture could not be altered");
  hashed=statistics.hashedBytes.load();measure();generate->click();
  require(view->property("pgn_vanity_busy").toBool(),"Tampered search start was not checked");
  wait([&]{return !view->property("pgn_vanity_busy").toBool();},"Tampered search did not settle");
  std::cout<<"tampered start: longest event-loop pause "<<pause()<<" ms, status \""<<status->text().toStdString()<<"\"\n";
  require(statistics.hashedBytes.load()-hashed>=helperBytes,"The tampered generator was not re-read");
  require(!commands().contains("--prepare"),"A tampered generator ran");
  require(status->text().contains("fingerprint"),"The refusal is not shown");
  require(statistics.uiThreadBytes.load()==onUi&&worst<150,"Refusing the tampered generator froze the page");

  // 5. After a refusal, typing re-reads the generator and refuses it too.
  prefix->setText("Abcdefg");
  wait([&]{return !view->property("pgn_vanity_validation_pending").toBool();},"Pattern check did not settle");
  require(!view->property("pgn_vanity_pattern_ready").toBool()&&!generate->isEnabled(),"A tampered generator was accepted while typing");
  require(commands().isEmpty(),"A tampered generator ran while typing");
  // The page says why once, in its status line; the pattern field does not repeat it.
  const auto* feedback=view->findChild<QLabel*>("pgn-vanity-pattern-feedback");
  require(feedback&&feedback->text().isEmpty()&&status->text().contains("fingerprint"),"The same refusal is told twice");
  delete view;app.processEvents();
 }catch(const std::exception& error){std::cerr<<"FAIL "<<error.what()<<" (check "<<checks<<")\n";return 1;}
 std::cout<<"PASS "<<checks<<" generator verification checks: worker-thread hashing, reuse while typing, full re-read before a search, tampered generator refused; inert helper, no keys or wallet\n";
 return 0;
}
