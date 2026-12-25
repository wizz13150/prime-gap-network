#include "diagnostics/flight_recorder.h"
#include "diagnostics/redaction.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QStorageInfo>
#include <QUuid>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <new>
#include <utility>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#if __has_include(<cxxabi.h>)
#include <cxxabi.h>
#endif
#endif

namespace pgn::diagnostics {
namespace {

constexpr qsizetype lineLimit = 4096;
constexpr std::size_t queueLimit = 4000;
constexpr qint64 tailBytes = 16 * 1024;

QString utc(qint64 ms)
{
    return QDateTime::fromMSecsSinceEpoch(ms).toUTC().toString(Qt::ISODateWithMs);
}

bool plainFile(const QFileInfo& file)
{
    return file.isFile() && !file.isSymLink() && !file.isJunction();
}

QByteArray encode(qint64 at, const QString& session, qint64 number, const QString& kind, const QJsonObject& detail)
{
    QJsonObject event{{"t", utc(at)}, {"s", session}, {"n", number}, {"kind", kind}};
    if (!detail.isEmpty()) event.insert("d", sharedRedactor().object(detail));
    auto line = QJsonDocument(event).toJson(QJsonDocument::Compact);
    if (line.size() > lineLimit) {
        event.insert("d", QJsonObject{{"too_long", qint64(line.size())}});
        line = QJsonDocument(event).toJson(QJsonDocument::Compact);
    }
    return line + '\n';
}

QJsonObject parse(const QByteArray& line)
{
    if (line.size() > lineLimit + 1) return {};
    const auto event = QJsonDocument::fromJson(line).object();
    return event.value("t").isString() && event.value("kind").isString() ? event : QJsonObject{};
}

} // namespace

FlightRecorder::FlightRecorder(FlightOptions options)
    : options_(std::move(options)), session_(QUuid::createUuid().toString(QUuid::Id128).left(6))
{
    if (!options_.now) options_.now = [] { return QDateTime::currentMSecsSinceEpoch(); };
    if (!options_.freeBytes) options_.freeBytes = [](const QString& path) { return QStorageInfo(path).bytesAvailable(); };
    thread_ = std::thread([this] { run(); });
}

FlightRecorder::~FlightRecorder()
{
    record("session_end");
    {
        const std::scoped_lock lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_all();
    thread_.join();
}

void FlightRecorder::record(const QString& kind, const QJsonObject& detail)
{
    const auto now = options_.now();
    {
        const std::scoped_lock lock(mutex_);
        if (stopping_) return;
        auto& budget = budgets_[kind];
        const auto minute = now / 60000;
        if (budget.minute != minute) {
            budget.minute = minute;
            budget.used = 0;
        }
        if (++budget.used > options_.eventsPerMinute) {
            ++budget.suppressed;
            return;
        }
        auto value = detail;
        if (budget.suppressed) value.insert("suppressed", std::exchange(budget.suppressed, 0));
        if (queue_.size() >= queueLimit) {
            queue_.pop_front();
            ++dropped_;
        }
        queue_.push_back({now, ++number_, kind, value});
    }
    wake_.notify_one();
}

bool FlightRecorder::transition(const QString& channel, const QJsonObject& state, const QString& kind)
{
    const auto encoded = QJsonDocument(state).toJson(QJsonDocument::Compact);
    const auto now = options_.now();
    auto detail = state;
    {
        const std::scoped_lock lock(mutex_);
        const auto known = channels_.constFind(channel);
        if (known != channels_.cend()) {
            if (*known == encoded) return false;
            detail.insert("previous_lasted_s", (now - since_.value(channel)) / 1000);
        }
        channels_.insert(channel, encoded);
        since_.insert(channel, now);
    }
    record(kind.isEmpty() ? channel : kind, detail);
    return true;
}

void FlightRecorder::flush(int timeoutMs)
{
    std::unique_lock lock(mutex_);
    const auto request = ++requested_;
    wake_.notify_one();
    written_.wait_for(lock, std::chrono::milliseconds(timeoutMs), [&] { return completed_ >= request; });
}

QStringList FlightRecorder::segments() const
{
    static const QRegularExpression name("\\Aflight-\\d{6}\\.jsonl\\z");
    QStringList result;
    for (const auto& file : QDir(options_.directory).entryInfoList({"flight-*.jsonl"}, QDir::Files, QDir::Name))
        if (plainFile(file) && name.match(file.fileName()).hasMatch()) result.append(file.filePath());
    return result;
}

void FlightRecorder::prune()
{
    auto files = segments();
    qint64 total = 0;
    for (const auto& file : files) total += QFileInfo(file).size();
    const auto oldest = options_.now() - options_.keepMs;
    while (files.size() > 1) {
        const QFileInfo first(files.first());
        if (total <= options_.totalBytes && first.lastModified().toMSecsSinceEpoch() >= oldest) return;
        const auto size = first.size();
        if (!QFile::remove(files.takeFirst())) return;
        total -= size;
    }
}

bool FlightRecorder::write(const QByteArray& lines)
{
    const auto failed = [this](const QString& reason) {
        const std::scoped_lock lock(mutex_);
        ++writeFailures_;
        lastError_ = reason;
        return false;
    };
    if (!QDir().mkpath(options_.directory)) return failed("The history folder cannot be created");
    const auto available = options_.freeBytes(options_.directory);
    if (available >= 0 && available < options_.reserveBytes) return failed("The disk is almost full");
    const auto files = segments();
    QString target = files.isEmpty() ? QString{} : files.last();
    if (target.isEmpty() || QFileInfo(target).size() + lines.size() > options_.segmentBytes) {
        const int next = target.isEmpty() ? 1 : QFileInfo(target).completeBaseName().mid(7).toInt() + 1;
        target = QDir(options_.directory).filePath(QStringLiteral("flight-%1.jsonl").arg(next, 6, 10, QChar('0')));
    }
    QFile file(target);
    if (!file.open(QIODevice::ReadWrite)) return failed(file.errorString());
    const auto size = file.size();
    // A crash or power cut may have left half a line: start on a fresh one.
    QByteArray block = lines;
    if (size > 0 && file.seek(size - 1) && file.read(1) != "\n") block.prepend('\n');
    if (!file.seek(size) || file.write(block) != block.size() || !file.flush()) {
        const auto reason = file.errorString();
        file.resize(size);
        return failed(reason);
    }
    file.close();
    prune();
    return true;
}

void FlightRecorder::describePreviousSession()
{
    const auto now = options_.now();
    const auto report = [&](const QString& kind, const QJsonObject& detail) {
        unwritten_.push_back({now, encode(now, session_, 0, kind, detail)});
    };
    const auto files = segments();
    if (!files.isEmpty()) {
        QFile file(files.last());
        if (file.open(QIODevice::ReadOnly)) {
            file.seek(std::max<qint64>(0, file.size() - tailBytes));
            const auto lines = file.readAll().split('\n');
            for (auto line = lines.crbegin(); line != lines.crend(); ++line) {
                const auto last = parse(*line);
                if (last.isEmpty()) continue;
                if (last.value("kind") != "session_end")
                    report("previous_session_not_closed",
                           {{"last_event_utc", last.value("t")}, {"last_kind", last.value("kind")}});
                break;
            }
        }
    }
    QFile marker(QDir(options_.directory).filePath("crash.txt"));
    if (plainFile(QFileInfo(marker)) && marker.open(QIODevice::ReadOnly)) {
        report("previous_session_crashed", {{"detail", QString::fromLatin1(marker.read(768)).simplified()},
            {"crash_utc", utc(QFileInfo(marker).lastModified().toMSecsSinceEpoch())}});
        marker.close();
        marker.remove();
    }
}

void FlightRecorder::run()
{
    auto retryAt = std::chrono::steady_clock::time_point{};
    bool described = false;
    for (;;) try {
        if (!std::exchange(described, true)) describePreviousSession();
        std::deque<Event> events;
        qint64 request = 0;
        bool last = false;
        {
            std::unique_lock lock(mutex_);
            const auto urgent = [this] { return stopping_ || requested_ > completed_; };
            if (unwritten_.empty()) wake_.wait(lock, [&] { return urgent() || !queue_.empty(); });
            // Gather a burst into one write; a crash loses at most this delay.
            wake_.wait_for(lock, std::chrono::milliseconds(options_.writeDelayMs), urgent);
            events.swap(queue_);
            request = requested_;
            last = stopping_;
        }
        for (const auto& event : events)
            unwritten_.push_back({event.at, encode(event.at, session_, event.number, event.kind, event.detail)});
        while (unwritten_.size() > queueLimit) {
            unwritten_.pop_front();
            const std::scoped_lock lock(mutex_);
            ++dropped_;
        }
        const auto now = std::chrono::steady_clock::now();
        const bool asked = last || request > completed_;
        if (!unwritten_.empty() && (asked || now >= retryAt)) {
            while (!unwritten_.empty()) {
                QByteArray block;
                std::size_t count = 0;
                while (count < unwritten_.size() && block.size() < 64 * 1024) block += unwritten_[count++].bytes;
                if (!write(block)) {
                    retryAt = now + std::chrono::milliseconds(options_.retryMs);
                    break;
                }
                unwritten_.erase(unwritten_.begin(), unwritten_.begin() + std::ptrdiff_t(count));
            }
        }
        {
            const std::scoped_lock lock(mutex_);
            completed_ = std::max(completed_, request);
        }
        written_.notify_all();
        if (last) return;
    } catch (const std::bad_alloc&) {
        // No memory left on this computer: these lines are lost, the recorder goes on and nobody waits for ever.
        bool last = false;
        {
            const std::scoped_lock lock(mutex_);
            dropped_ += qint64(unwritten_.size());
            completed_ = requested_;
            last = stopping_;
        }
        unwritten_.clear();
        written_.notify_all();
        if (last) return;
    }
}

FlightHistory FlightRecorder::history(qint64 maximumBytes)
{
    flush();
    FlightHistory result;
    const auto files = segments();
    qsizetype first = files.size();
    while (first > 0) {
        const auto size = QFileInfo(files[first - 1]).size();
        if (result.bytesOnDisk + size > maximumBytes) {
            result.truncated = true;
            break;
        }
        result.bytesOnDisk += size;
        --first;
    }
    for (const auto& path : files.mid(first)) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) continue;
        while (!file.atEnd()) {
            const auto line = file.readLine();
            if (line.trimmed().isEmpty()) continue;
            const auto event = parse(line);
            if (event.isEmpty()) ++result.unreadableLines;
            else result.events.append(event);
        }
    }
    return result;
}

QJsonObject FlightRecorder::status() const
{
    const std::scoped_lock lock(mutex_);
    QJsonObject result{{"session", session_}, {"recorded", number_}, {"lost", dropped_}, {"write_failures", writeFailures_}};
    if (!lastError_.isEmpty()) result.insert("last_error", sharedRedactor().text(lastError_));
    return result;
}

namespace {

std::mutex installedMutex;
FlightRecorder* installed = nullptr;

} // namespace

void installRecorder(FlightRecorder* recorder)
{
    const std::scoped_lock lock(installedMutex);
    installed = recorder;
}

void recordEvent(const QString& kind, const QJsonObject& detail)
{
    const std::scoped_lock lock(installedMutex);
    if (installed) installed->record(kind, detail);
}

qint64 recordedEvents()
{
    const std::scoped_lock lock(installedMutex);
    return installed ? installed->status().value("recorded").toInteger(-1) : -1;
}

void recordTransition(const QString& channel, const QJsonObject& state)
{
    const std::scoped_lock lock(installedMutex);
    if (installed) installed->transition(channel, state);
}

#ifdef Q_OS_WIN
namespace {

wchar_t crashFile[1024];
LPTOP_LEVEL_EXCEPTION_FILTER previousFilter = nullptr;
std::terminate_handler previousTerminate = nullptr;

// Runs inside a broken process: fixed buffers and system calls only.
void leaveMarker(const char* kind, unsigned long code, const void* address, const char* more = "")
{
    char text[768];
    HMODULE module = nullptr;
    char name[MAX_PATH] = "unknown";
    if (address && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                      static_cast<const char*>(address), &module) && module) {
        char path[MAX_PATH] = {};
        GetModuleFileNameA(module, path, MAX_PATH - 1);
        const char* file = path;
        for (const char* at = path; *at; ++at)
            if (*at == '\\') file = at + 1;
        lstrcpynA(name, file, MAX_PATH);
    }
    const auto offset = module ? static_cast<const char*>(address) - reinterpret_cast<const char*>(module) : 0;
    const int length = std::snprintf(text, sizeof(text), "%s code 0x%08lx in %.80s at +0x%llx%s", kind, code, name,
                                     static_cast<unsigned long long>(offset), more);
    const auto file = CreateFileW(crashFile, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(file, text, DWORD(std::clamp(length, 0, int(sizeof(text)) - 1)), &written, nullptr);
    CloseHandle(file);
}

LONG WINAPI onException(EXCEPTION_POINTERS* failure)
{
    leaveMarker("exception", failure->ExceptionRecord->ExceptionCode, failure->ExceptionRecord->ExceptionAddress);
    return previousFilter ? previousFilter(failure) : EXCEPTION_CONTINUE_SEARCH;
}

[[noreturn]] void onTerminate()
{
    // What was thrown and where: the stack is still whole when nobody catches the error.
    static std::atomic_flag entered = ATOMIC_FLAG_INIT;
    if (entered.test_and_set()) std::abort();
    static char more[480];
    int at = 0;
    const auto add = [&at](const char* format, auto value) {
        const int written = std::snprintf(more + at, sizeof(more) - std::size_t(at), format, value);
        at = std::min(int(sizeof(more)) - 1, at + std::max(0, written));
    };
#if __has_include(<cxxabi.h>)
    if (const auto* type = abi::__cxa_current_exception_type()) add(" type %.60s", type->name());
#endif
    if (std::current_exception()) {
        try { throw; }
        catch (const std::exception& error) { add(" says %.140s", error.what()); }
        catch (...) {}
    }
    leaveMarker("unhandled C++ error", 0, nullptr, more);  // the addresses are added below, if they can be read
    void* frames[24];
    const auto count = CaptureStackBackTrace(1, DWORD(std::size(frames)), frames, nullptr);
    const auto* self = reinterpret_cast<const char*>(GetModuleHandleW(nullptr));
    MEMORY_BASIC_INFORMATION page{};
    for (int i = 0, told = 0; i < count && told < 12; ++i)
        if (VirtualQuery(frames[i], &page, sizeof(page)) && page.AllocationBase == self) {
            add(told++ ? " +0x%llx" : " from +0x%llx", static_cast<unsigned long long>(static_cast<const char*>(frames[i]) - self));
        }
    leaveMarker("unhandled C++ error", 0, nullptr, more);
    if (previousTerminate) previousTerminate();
    std::abort();
}

} // namespace

void installCrashMarker(const QString& file)
{
    const auto path = QDir::toNativeSeparators(file);
    if (path.size() >= qsizetype(std::size(crashFile))) return;
    crashFile[path.toWCharArray(crashFile)] = 0;
    if (previousTerminate) return;
    previousFilter = SetUnhandledExceptionFilter(onException);
    previousTerminate = std::set_terminate(onTerminate);
}
#else
void installCrashMarker(const QString&) {}
#endif

} // namespace pgn::diagnostics
