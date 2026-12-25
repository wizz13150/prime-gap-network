#pragma once

#include "ui/benchmark_pass_steps.h"
#include "ui/diagnostic_capture_view.h"
#include "ui/diagnostic_doctor_view.h"
#include "ui/diagnostic_timeline_view.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <array>

namespace gallery::fixtures {

inline constexpr std::array passRates{9.1e9, 9.42e9, 9.31e9, 9.38e9, 9.35e9, 9.40e9};

inline void addPass(pgn::ui::BenchmarkPassSteps& steps, double rate)
{
    steps.add(rate, QString::number(rate / 1e9, 'f', 2) + " billion/s");
}

inline QList<pgn::diagnostics::Check> diagnosticChecks(bool problem)
{
    using namespace pgn::diagnostics;
    QList<Check> all;
    const QList<CheckGroup> groups{CheckGroup::System, CheckGroup::Network, CheckGroup::Chain, CheckGroup::Wallet,
                                  CheckGroup::Engine, CheckGroup::Tickets, CheckGroup::Gpu, CheckGroup::Updater};
    for (int g = 0; g < groups.size(); ++g) {
        for (int i = 0; i < 3; ++i) {
            const bool missing = problem && g == 5 && !i;
            Check c;
            c.id = QString("T%1-0%2").arg(g).arg(i);
            c.group = groups[g];
            c.state = missing ? CheckState::Problem : CheckState::Ok;
            c.title = c.id;
            c.evidence = missing ? "No ticket is offered." : "Fine.";
            c.measuredAt = QDateTime::currentMSecsSinceEpoch();
            all.append(c);
        }
    }
    return all;
}

inline QWidget* diagnosticRecording(QWidget* parent = nullptr)
{
    return pgn::ui::createDiagnosticCaptureView({}, [n = 0]() mutable {
        ++n;
        return QJsonObject{{"schema", "T"}, {"text", QString(80 + 60 * (n % 4), 'x')}};
    }, parent);
}

inline QJsonObject diagnosticEvent(qint64 ms, const QString& kind, const QJsonObject& more = {})
{
    return {{"t", QDateTime::fromMSecsSinceEpoch(ms).toUTC().toString(Qt::ISODateWithMs)}, {"kind", kind}, {"d", more}};
}

inline QJsonArray diagnosticHistory(qint64 now)
{
    QJsonArray history{diagnosticEvent(now - 6900000, "session_start")};
    for (int i = 0; i < 30; ++i)
        history.append(diagnosticEvent(now - 6800000 + i * 210000, i % 5 ? "chain_height" : "node",
            i % 5 ? QJsonObject{{"height", 18400 + i}} : QJsonObject{{"host", "b.example"}, {"ok", i % 10 != 0}, {"http_status", 503}}));
    return history;
}

inline void presentEvents(QWidget* view, const QJsonArray& history, qint64 now)
{
    pgn::ui::presentDiagnosticTimeline(view, pgn::diagnostics::timeline(history), pgn::diagnostics::timelineTracks(history, now), now);
}

}  // namespace gallery::fixtures
