"""C26. Exercise the page, its runner and its QProcess timer with an inert child."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from incident_native import ROOT, build


PROBE = r"""
#include "ui/benchmark_cpu_page.h"
#include "mining/benchmark_cpu_runner.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QLabel>
#include <QPushButton>
#include <QTemporaryDir>
#include <QThread>
#include <iostream>

using namespace pgn::mining::bench;

#define REQUIRE(x) do { if (!(x)) { std::cerr << __LINE__ << " failed: " << #x << '\n'; return 1; } } while (0)

// The only executable started by the transport is this probe itself. No work or RPC.
int controller()
{
    for (std::string line; std::getline(std::cin, line);) {
        const auto cmd = QJsonDocument::fromJson(QByteArray::fromStdString(line)).object();
        const auto action = cmd["action"].toString();
        QJsonObject reply{{"id", cmd["id"].toInt()}, {"ok", true}};
        if (action == "inventory")
            reply.insert("inventory", QJsonObject{{"cpu_name", "fixture"}, {"maximum_workers", 1},
                                                 {"available_cpus", QJsonArray{0}},
                                                 {"topology", QJsonArray{QJsonObject{{"cpus", QJsonArray{0}}}}}});
        if (action == "probe") reply.insert("status", QJsonObject{{"request_sha256", QString(64, 'a')}});
        std::cout << QJsonDocument(reply).toJson(QJsonDocument::Compact).constData() << std::endl;
        if (action == "close") {
            if (qEnvironmentVariableIsSet("PGN_C26_DRAIN")) QThread::msleep(8000);
            return 0;
        }
    }
    return 0;
}

bool until(std::function<bool()> ready, int ms = 5000)
{
    QElapsedTimer clock;
    clock.start();
    while (!ready() && clock.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(2);
    }
    return ready();
}

int main(int argc, char **argv)
{
    if (argc > 1 && std::string(argv[1]) == "--workspace") return controller();
    QApplication app(argc, argv);
    QTemporaryDir root;
    REQUIRE(root.isValid());
    qunsetenv("PGN_C26_DRAIN");
    ProcessCpuLineTransport *child = nullptr;
    auto factory = [&]() {
        auto transport = std::make_unique<ProcessCpuLineTransport>(app.applicationFilePath(), root.path());
        child = transport.get();
        child->killAfterMs = 1000;
        return transport;
    };
    std::unique_ptr<QWidget> page(pgn::ui::createBenchmarkCpuPage(root.path(), factory, QString::fromUtf8(argv[1])));
    auto *run = page->findChild<QPushButton*>("pgn-benchmark-cpu-run");
    auto *stop = page->findChild<QPushButton*>("pgn-benchmark-cpu-stop");
    auto *phase = page->findChild<QLabel*>("pgn-benchmark-cpu-phase");
    auto outcome = [&] { return page->property("pgn_benchmark_cpu_outcome").toString(); };
    auto started = [&] { return phase->text().startsWith("Warming up"); };
    REQUIRE(run && stop && phase && run->isEnabled());
    run->click();
    REQUIRE(until(started));
    QElapsedTimer elapsed;
    elapsed.start();
    stop->click();
    REQUIRE(until([&] { return outcome() == "cancelled" && !child->running(); }));
    REQUIRE(run->isEnabled() && elapsed.elapsed() < child->killAfterMs);
    run->click();
    REQUIRE(until(started));
    REQUIRE(!until([&] { return !child->running() || !outcome().isEmpty(); }, 1300));

    auto audit = [&](QString device, int workers) {
        pgn::ui::presentBenchmarkCpuController(page.get(), device, {{"enabled", false}, {"active_workers", workers}}, true);
    };
    audit("CPU/A", 1);
    REQUIRE(until([&] { return outcome() == "yielded" && !child->running(); }));
    REQUIRE(!run->isEnabled() && phase->text().contains("Nothing was saved"));
    audit("CPU/B", 1);
    audit("CPU/A", 0);
    REQUIRE(!run->isEnabled());
    audit("CPU/B", 0);
    REQUIRE(run->isEnabled());

    // A refused start must neither erase nor renew the first drain deadline.
    qputenv("PGN_C26_DRAIN", "1");
    run->click();
    REQUIRE(until(started));
    stop->click();
    REQUIRE(until([&] { return outcome() == "cancelled"; }));
    REQUIRE(child->running() && run->isEnabled());
    child->killAfterMs = 6000; // distinguish a new stop from the already armed 1 s timer
    run->click();
    REQUIRE(until([&] { return outcome() == "error"; }));
    REQUIRE(phase->text().contains("still stopping"));
    REQUIRE(until([&] { return !child->running(); }, 3000));
    REQUIRE(QDir(root.filePath("data/runtime/benchmarks")).entryList({"cpu-w1-*.json"}).isEmpty());
    return 0;
}
"""


class CpuTimerTest(unittest.TestCase):
    def test_restart_audit_and_refused_start(self):
        with tempfile.TemporaryDirectory() as d:
            folder = Path(d)
            cpp = folder / 'c26.cpp'
            cpp.write_text(PROBE, encoding='utf-8')
            exe, env = build(cpp, folder, extra=[ROOT / 'src/ui/benchmark_cpu_page.cpp'])
            subprocess.run([exe, ROOT / 'data/benchmark/W1-cpu.json'], cwd=d, env=env, check=True, timeout=40)
