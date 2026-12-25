#pragma once
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QStringList>
#include <QThreadPool>
#include <atomic>
#include <functional>
#include <memory>
#include <new>
#include <utility>

namespace pgn::engine {
// What a program that only reads and answers once gave back.
struct ReadingAnswer {
    enum class End { Answered, NotStarted, TimedOut, TooLong };
    End end = End::NotStarted;
    bool normalExit = false;
    int code = -1;
    QByteArray output, errors;   // errors: its last 2048 bytes
};

// Starting a program holds the thread that starts it: the time of an antivirus scan, or of a disk that is busy elsewhere
// (0.7 to 2 s measured for a new program, up to 15 s on 23 Dec 2026). A reading asked every few seconds must never hold
// the window for it: the program is started, waited for and closed on another thread, and answers on the owner's.
// Only for programs that read. When the owner goes, the program is stopped and nothing is answered.
inline void readProgram(QObject* owner, const QString& program, const QStringList& arguments, int timeoutMs, qint64 mostBytes,
                        std::function<void(ReadingAnswer)> answer)
{
    auto* application = QCoreApplication::instance();
    if (!application) return;
    // Its own threads: a long calculation of another tab never delays these readings, nor the reverse. They belong to the
    // application, so that a start Windows never answers is covered by the guard that ends a closing Horizon (ExitGuard).
    static QPointer<QThreadPool> readers;
    if (!readers) {
        readers = new QThreadPool(application);
        readers->setMaxThreadCount(4);
    }
    auto stopped = std::make_shared<std::atomic_bool>(false);
    auto* asked = new QObject(owner);
    QObject::connect(asked, &QObject::destroyed, asked, [stopped] { stopped->store(true); }, Qt::DirectConnection);
    readers->start([=, asked = QPointer<QObject>(asked), answer = std::move(answer)] {
        ReadingAnswer result;
        // Without memory left the program is not read this time: the error would otherwise end Horizon from this thread.
        if (!stopped->load()) try {
            QProcess process;
            QElapsedTimer clock;
            clock.start();
            const auto collect = [&] {
                result.output += process.readAllStandardOutput();
                result.errors = (result.errors + process.readAllStandardError()).right(2048);
            };
            process.start(program, arguments);
            if (process.waitForStarted(timeoutMs)) {
                process.closeWriteChannel();
                result.end = ReadingAnswer::End::Answered;
                while (process.state() != QProcess::NotRunning && !process.waitForFinished(50)) {
                    collect();
                    if (result.output.size() > mostBytes) result.end = ReadingAnswer::End::TooLong;
                    else if (clock.elapsed() >= timeoutMs) result.end = ReadingAnswer::End::TimedOut;
                    else if (!stopped->load()) continue;
                    process.kill();
                    process.waitForFinished(1500);
                    break;
                }
                collect();
                if (result.output.size() > mostBytes) result.end = ReadingAnswer::End::TooLong;
                result.normalExit = process.exitStatus() == QProcess::NormalExit;
                result.code = process.exitCode();
            } else if (process.state() != QProcess::NotRunning) result.end = ReadingAnswer::End::TimedOut;
        } catch (const std::bad_alloc&) { result = {}; }
        auto* app = QCoreApplication::instance();
        if (!app || stopped->load()) return;
        QMetaObject::invokeMethod(app, [asked, answer, result = std::move(result)] {
            if (!asked) return;
            // The answer may delete the owner: what it is given stays whole until it returns.
            asked->setParent(nullptr);
            asked->deleteLater();
            answer(result);
        }, Qt::QueuedConnection);
    });
}
} // namespace pgn::engine
