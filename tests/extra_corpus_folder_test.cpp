#include "app/extra_corpus_folder.h"

#include <QCoreApplication>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QThreadPool>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

// The window asks for the folder of the extra corpus every second. The disk may take many seconds to answer:
// the window is told "nothing yet" at once, and is called back when the answer is there.
namespace {
void need(bool good, const char* what) {
    if (!good) { std::fprintf(stderr, "FAIL: %s\n", what); std::exit(1); }
}
template <class Done> bool until(Done done) {
    QElapsedTimer clock;
    clock.start();
    while (!done() && !clock.hasExpired(10000)) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return done();
}
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir first, second;
    need(first.isValid() && second.isValid(), "temporary folders");
    auto* pool = QThreadPool::globalInstance();
    pool->setMaxThreadCount(1);
    QSemaphore disk, taken;
    const auto busy = [&] { pool->start([&] { taken.release(); disk.acquire(); }); taken.acquire(); };

    int told = 0;
    pgn::app::CorpusFolder folder(&app, [&] { ++told; });
    busy();  // the disk does not answer
    for (int second_ = 0; second_ < 20; ++second_) need(!folder.look(first.path()), "nothing is known while the disk is silent");
    QCoreApplication::processEvents();
    need(told == 0, "nobody is called back without an answer");
    disk.release();
    need(until([&] { return told == 1; }), "the answer calls back");
    const auto facts = folder.look(first.path());
    need(facts && facts->folder == first.path() && facts->problem.isEmpty() && facts->free, "the folder as its disk answers");
    need(pool->waitForDone(5000), "one question for twenty looks");
    QCoreApplication::processEvents();
    need(told == 1, "one answer for twenty looks");

    busy();
    need(!folder.look(second.path()), "another folder never shows the facts of the former one");
    disk.release();
    need(until([&] { return told == 2; }), "the other folder answers");
    need(folder.look(second.path())->folder == second.path(), "the facts of the other folder");

    const auto path = first.filePath("state.json"), devices = first.filePath("state-devices.json");
    const auto read = [](const QString& name) { QFile file(name); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray(); };
    need(pgn::app::replaceFile(devices, "first, longer") && pgn::app::replaceFile(devices, "second"), "a file is replaced");
    need(read(devices) == "second" && !QFile::exists(devices + ".new"), "whole, and alone");
    need(!pgn::app::replaceFile(first.filePath("absent/state.json"), "x"), "a folder that left is told");

    std::vector<std::string> seen;
    pgn::app::RecoveryStateFile state(&app, [&](auto& contents) {
        need(contents.path == path && contents.audited == 2 && contents.lists == 1, "what a linked computer is told");
        seen.push_back(contents.state.status);
    });
    const auto write = [&](const char* status) {
        const auto ticket = [](int number, bool local) {
            return QJsonObject{{"id", number}, {"report", "a"}, {"local", local}};
        };
        need(pgn::app::replaceFile(path, QJsonDocument(QJsonObject{{"status", status},
            {"tickets", QJsonArray{ticket(1, true), ticket(2, false)}}}).toJson()), "the service writes");
    };
    const auto settle = [&] { need(pool->waitForDone(5000), "read"); QCoreApplication::processEvents(); QCoreApplication::processEvents(); };
    write("one");
    busy();
    for (int second_ = 0; second_ < 5; ++second_) state.look(path);
    QCoreApplication::processEvents();
    need(seen.empty(), "the window does not wait for the disk");
    disk.release();
    need(until([&] { return seen.size() == 1; }) && seen[0] == "one", "then the state is shown once");
    state.look(path);
    settle();
    need(seen.size() == 1, "an unchanged file is not read again");
    write("another");
    state.look(path);
    need(until([&] { return seen.size() == 2; }) && seen[1] == "another", "a new state is shown");
    state.look({});
    state.look(path);
    need(until([&] { return seen.size() == 3; }), "turned off and on again, the same file is shown again");
    busy();
    write("late");
    state.look(path);
    state.look({});
    disk.release();
    settle();
    need(seen.size() == 3, "the state of a corpus that was turned off is dropped");
    std::puts("extra corpus folder: OK");
}
