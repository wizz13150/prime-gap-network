// Benchmark tab · the "CPU score" page, off screen, with a fake controller that answers from the real W1 table.
#include "ui/benchmark_cpu_page.h"
#include "mining/benchmark_cpu_runner.h"

#include <QApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>

#include <iostream>
#include <memory>

#define REQUIRE(x) do { if (!(x)) { std::cerr << "FAIL line " << __LINE__ << ": " << #x << '\n'; return 1; } } while (0)

using namespace pgn::mining::bench;

namespace {

QJsonObject table;   // the real W1 table, read from the path given to the test

QJsonObject sliceAt(const QString& start)
{
    for (const auto& v : table.value("slices").toArray())
        if (v.toObject().value("start").toString() == start) return v.toObject();
    return {};
}

// Follows the controller's protocol; answers each probe with the table's own answer (or a wrong one on request).
class Fake final : public CpuLineTransport {
public:
    bool wrongGap = false;
    void start() override {}
    void stop() override {}
    void send(const QByteArray& line) override
    {
        const auto c = QJsonDocument::fromJson(line).object();
        const auto action = c.value("action").toString();
        QJsonObject reply{{"id", c.value("id")}, {"ok", true}};
        QJsonObject status{{"error", QJsonValue()}, {"result_ready", false}};
        if (action == "inventory") {
            reply.insert("inventory", QJsonObject{{"cpu_name", "Fixture CPU 8000"}, {"maximum_workers", 2},
                                                  {"available_cpus", QJsonArray{0, 1}},
                                                  {"topology", QJsonArray{QJsonObject{{"cpus", QJsonArray{0}}},
                                                                          QJsonObject{{"cpus", QJsonArray{1}}}}}});
        } else if (action == "probe") {
            slice_ = sliceAt(c.value("request").toObject().value("start").toString());
            digest_ = QString(64, QChar('a' + (++n_ % 6)));
            status.insert("request_sha256", digest_);
        } else if (action == "status") {
            status.insert("result_ready", true);
        } else if (action == "result") {
            reply.insert("result", QJsonObject{{"state", "PROBE_COMPLETE"}, {"counts", slice_.value("counts")},
                                               {"completed_positions", table.value("slice_positions")},
                                               {"request_sha256", digest_}});
        } else if (action == "evidence") {
            QJsonArray best;
            for (const auto& g : slice_.value("gaps").toArray()) best.append(g);
            if (wrongGap) best.append(QJsonObject{{"lower_prime", "150000000000000000001"}, {"gap", 999}});
            reply.insert("evidence", QJsonObject{{"best", best}, {"candidate_tests", "1"}, {"request_sha256", digest_}});
        }
        reply.insert("status", status);
        const auto out = QJsonDocument(reply).toJson(QJsonDocument::Compact);
        QTimer::singleShot(0, [this, out] { if (onLine) onLine(out); });
    }

private:
    QJsonObject slice_;
    QString digest_;
    int n_ = 0;
};

bool waitOutcome(QWidget* page)
{
    for (int i = 0; i < 400 && page->property("pgn_benchmark_cpu_outcome").toString().isEmpty(); ++i) {
        QEventLoop l;
        QTimer::singleShot(25, &l, &QEventLoop::quit);
        l.exec();
    }
    return !page->property("pgn_benchmark_cpu_outcome").toString().isEmpty();
}

}  // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    const QString path = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QStringLiteral("data/benchmark/W1-cpu.json");
    QFile f(path);
    REQUIRE(f.open(QIODevice::ReadOnly));
    table = QJsonDocument::fromJson(f.readAll()).object();
    REQUIRE(!table.isEmpty());
    QTemporaryDir root;
    REQUIRE(root.isValid());

    bool wrong = false;
    auto factory = [&wrong]() -> std::unique_ptr<CpuLineTransport> {
        auto t = std::make_unique<Fake>();
        t->wrongGap = wrong;
        return t;
    };

    // 1. Ready: the table is read, the button is on.
    {
        std::unique_ptr<QWidget> page(pgn::ui::createBenchmarkCpuPage(root.path(), factory, path));
        page->resize(1000, 700);
        page->show();
        auto* run = page->findChild<QPushButton*>("pgn-benchmark-cpu-run");
        auto* phase = page->findChild<QLabel*>("pgn-benchmark-cpu-phase");
        REQUIRE(run && phase && run->isEnabled() && phase->text().startsWith("Ready"));
        REQUIRE(page->property("pgn_benchmark_cpu_workload").toString() == table.value("sha256").toString());

        // 2. A mining CPU controller that mines or audits keeps the button off; when it stops, the button comes back.
        pgn::ui::presentBenchmarkCpuController(page.get(), "CPU/FIXTURE/0", {{"enabled", true}}, true);
        REQUIRE(!run->isEnabled() && page->property("pgn_benchmark_cpu_busy").toBool() && phase->text().contains("audit"));
        pgn::ui::presentBenchmarkCpuController(page.get(), "CPU/FIXTURE/0", {{"enabled", false}, {"active_workers", 2}}, true);
        REQUIRE(!run->isEnabled());
        pgn::ui::presentBenchmarkCpuController(page.get(), "CPU/FIXTURE/0", {{"enabled", false}, {"active_workers", 0}}, true);
        REQUIRE(run->isEnabled());
        pgn::ui::presentBenchmarkCpuController(page.get(), "CPU/FIXTURE/0", {{"enabled", true}}, false);   // gone
        REQUIRE(run->isEnabled());

        // 3. A full run: every answer right (counts, gaps), a rate in words, a receipt saved, one history row.
        QDir(root.path()).mkpath("data/27fef3c5/light-worker/tickets/t1");
        QFile report(root.path() + "/data/27fef3c5/light-worker/tickets/t1/report.json");
        REQUIRE(report.open(QIODevice::WriteOnly));
        report.write(R"({"body":{"positions":"2500000000000"}})");
        report.close();
        run->click();
        REQUIRE(waitOutcome(page.get()));
        REQUIRE(page->property("pgn_benchmark_cpu_outcome").toString() == "saved");
        REQUIRE(page->findChild<QLabel*>("pgn-benchmark-cpu-rate")->text().contains("positions per second"));
        REQUIRE(page->findChild<QLabel*>("pgn-benchmark-cpu-meaning")->text().contains("one range of this network"));
        REQUIRE(page->findChild<QTableWidget*>("pgn-benchmark-cpu-passes")->rowCount() >= 6);
        REQUIRE(page->findChild<QTableWidget*>("pgn-benchmark-cpu-history")->rowCount() == 1);
        const auto last = page->property("pgn_benchmark_cpu_last").toJsonObject();
        REQUIRE(last.value("cpu_name").toString() == "Fixture CPU 8000" && !last.value("network_published").toBool());
        REQUIRE(last.value("workload").toObject().value("sha256").toString() == table.value("sha256").toString());
        REQUIRE(QDir(root.path() + "/data/runtime/benchmarks").entryList({"cpu-w1-*.json"}).size() == 1);
        REQUIRE(run->isEnabled());
        if (argc > 2) { QEventLoop loop; QTimer::singleShot(1200, &loop, &QEventLoop::quit); loop.exec(); page->grab().save(QString::fromLocal8Bit(argv[2])); }
    }

    // 4. A wrong answer (a gap the table does not have): no result, nothing saved, said plainly.
    {
        wrong = true;
        std::unique_ptr<QWidget> page(pgn::ui::createBenchmarkCpuPage(root.path(), factory, path));
        REQUIRE(page->findChild<QTableWidget*>("pgn-benchmark-cpu-history")->rowCount() == 1);   // the earlier one
        page->findChild<QPushButton*>("pgn-benchmark-cpu-run")->click();
        REQUIRE(waitOutcome(page.get()));
        REQUIRE(page->property("pgn_benchmark_cpu_outcome").toString() == "wrong-answer");
        REQUIRE(page->findChild<QLabel*>("pgn-benchmark-cpu-phase")->text().startsWith("Wrong answer"));
        REQUIRE(page->findChild<QLabel*>("pgn-benchmark-cpu-rate")->text().isEmpty());
        REQUIRE(QDir(root.path() + "/data/runtime/benchmarks").entryList({"cpu-w1-*.json"}).size() == 1);
        wrong = false;
    }

    // 4b. CPU mining or a CPU audit starts during a measurement: the benchmark stops at once and saves nothing.
    {
        std::unique_ptr<QWidget> page(pgn::ui::createBenchmarkCpuPage(root.path(), factory, path));
        auto* run = page->findChild<QPushButton*>("pgn-benchmark-cpu-run");
        run->click();
        REQUIRE(!run->isEnabled());
        pgn::ui::presentBenchmarkCpuController(page.get(), "CPU/FIXTURE/0", {{"enabled", true}}, true);
        REQUIRE(waitOutcome(page.get()));
        REQUIRE(page->property("pgn_benchmark_cpu_outcome").toString() == "yielded");
        REQUIRE(page->findChild<QLabel*>("pgn-benchmark-cpu-phase")->text().contains("they always come first"));
        REQUIRE(QDir(root.path() + "/data/runtime/benchmarks").entryList({"cpu-w1-*.json"}).size() == 1);
        REQUIRE(!run->isEnabled());   // still busy: no new run
        pgn::ui::presentBenchmarkCpuController(page.get(), "CPU/FIXTURE/0", {{"enabled", true}}, true);   // next tick
        REQUIRE(page->findChild<QLabel*>("pgn-benchmark-cpu-phase")->text().contains("Nothing was saved"));
        pgn::ui::presentBenchmarkCpuController(page.get(), "CPU/FIXTURE/0", {{"enabled", false}}, true);
        REQUIRE(run->isEnabled());
    }

    // 5. No CPU engine installed: said, never a crash.
    {
        std::unique_ptr<QWidget> page(pgn::ui::createBenchmarkCpuPage(
            root.path(), [] { return std::unique_ptr<CpuLineTransport>(); }, path));
        page->findChild<QPushButton*>("pgn-benchmark-cpu-run")->click();
        REQUIRE(page->findChild<QLabel*>("pgn-benchmark-cpu-phase")->text().contains("not installed"));
    }

    // 6. No workload table: the button stays off, with the reason.
    {
        std::unique_ptr<QWidget> page(pgn::ui::createBenchmarkCpuPage(root.path(), factory, root.path() + "/none.json"));
        REQUIRE(!page->findChild<QPushButton*>("pgn-benchmark-cpu-run")->isEnabled());
        REQUIRE(page->findChild<QLabel*>("pgn-benchmark-cpu-phase")->text().contains("cannot run"));
    }

    // 7. As Horizon builds it (no path): the table compiled into the program from pgn.qrc, the same as data/.
    {
        std::unique_ptr<QWidget> page(pgn::ui::createBenchmarkCpuPage(root.path(), factory));
        REQUIRE(page->findChild<QPushButton*>("pgn-benchmark-cpu-run")->isEnabled());
        REQUIRE(page->findChild<QLabel*>("pgn-benchmark-cpu-phase")->text().startsWith("Ready"));
        REQUIRE(page->property("pgn_benchmark_cpu_workload").toString() == table.value("sha256").toString());
    }

    std::cout << "PASS benchmark cpu page\n";
    return 0;
}
