#pragma once
// Benchmark tab · "CPU score" page (study of 9 Dec 2026, plan step 6, CPU side): measure this processor on the
// fixed PGN Mark W1 slices, every answer checked, then say the result in plain words and keep it on this computer.
#include <QJsonObject>
#include <QString>
#include <QWidget>

#include <functional>
#include <memory>

namespace pgn::mining::bench { class CpuLineTransport; }

namespace pgn::ui {

// Makes the line transport to a CPU controller for one benchmark page. Empty: the shipped controller next to
// Horizon (EngineRuntime/cpu/horizon-cpu-controller), in a workspace of its own under the data root.
using BenchmarkCpuTransportFactory = std::function<std::unique_ptr<pgn::mining::bench::CpuLineTransport>()>;

QWidget* createBenchmarkCpuPage(const QString& root, BenchmarkCpuTransportFactory factory = {},
                                const QString& workloadPath = {}, QWidget* parent = nullptr);

// The mining CPU controllers' telemetry (main.cpp, cpuFleet->onTelemetry): while one of them mines or audits,
// the benchmark does not start, so it never slows an audit or takes the processor from mining.
void presentBenchmarkCpuController(QWidget* page, const QString& device, const QJsonObject& status, bool connected);

}  // namespace pgn::ui
