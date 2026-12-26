#include "app/extra_corpus_folder.h"

#include <QCoreApplication>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QThreadPool>

#include <cstdio>
#include <cstdlib>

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
    std::puts("extra corpus folder: OK");
}
