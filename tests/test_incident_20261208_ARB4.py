"""ARB4. Real Light wallet process handling and the Qt History and Balances widgets."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from incident_native import CORE, ROOT, TESTS, build

HEADERS = r'''
#include <QtWidgets/QtWidgets>
#include <QCryptographicHash>
#include "ui/wallet_core_view.h"
#include "ui/wallet_history_view.h"
#include "ui/wallet_style.h"
#include "wallet/currency_units.h"
#include "wallet/exact_rpc_money.h"

namespace pgn::ui {
// No metrics provider. Only the unrelated network chart is replaced by a blank widget.
QWidget* createNetworkMetricsView(NetworkMetricsHub*) { return new QWidget; }
namespace {
'''

PROBE = r'''
} // namespace pgn::ui

int main(int argc, char** argv) {
    if (argc == 4 && QByteArray(argv[1]) == "--fake-worker")
        return fakeWorker(QString::fromLocal8Bit(argv[2]), QString::fromLocal8Bit(argv[3]));
    QApplication app(argc, argv);
    QTemporaryDir dir;
    if (!dir.isValid()) return 2;
    const auto script = dir.filePath("pages.txt"), counter = dir.filePath("calls.txt");
    const pgn::app::HorizonC3Command worker{QCoreApplication::applicationFilePath(),
                                            {"--fake-worker", script, counter}};
    pgn::app::HorizonLightWallet wallet(nullptr, dir.path(), dir.path(), QString(64, '0'), {}, worker);
    int reads = 0;
    write(script, {summary(10, 10, true)});
    std::unique_ptr<QWidget> panel(pgn::ui::createLightWalletAccountView(
        [&](const QString& method, const QJsonArray& args, auto done) {
            if (method == "listtransactions") {
                ++reads;
                check(args == pgn::ui::walletHistoryParameters(), "the normal history request");
            }
            wallet.request(method, args, std::move(done));
        }, nullptr, false));
    auto* balance = panel->findChild<QLabel*>("pgn-wallet-balance-available");
    auto* table = panel->findChild<QTableWidget*>("pgn-wallet-transactions");
    auto* status = panel->findChild<QLabel*>("pgn-wallet-history-status");
    auto* empty = panel->findChild<QLabel*>("pgn-wallet-history-empty");
    QPushButton* refresh = nullptr;
    for (auto* button : panel->findChildren<QPushButton*>())
        if (button->text() == "Refresh wallet") refresh = button;
    if (!balance || !table || !status || !empty || !refresh) return 3;
    auto visible = [&](qint64 amount, QChar id) {
        const auto money = pgn::wallet::formatAtomicPgn(amount);
        return balance->text() == money + " PGN" && table->rowCount() == 1
            && table->item(0, 0) && table->item(0, 0)->toolTip().contains(QString(64, id))
            && table->item(0, 3) && table->item(0, 3)->text() == money
            && panel->property("pgn_wallet_history_rows").toInt() == 1 && empty->isHidden();
    };
    QCoreApplication::processEvents();
    waitIdle(wallet);
    check(!wallet.busy() && reads == 1 && calls(counter) == 1 && visible(500, 'a'),
          "the first complete snapshot is rendered by the panel");
    const auto reload = [&](QList<QByteArray> pages, int expected) {
        check(QFile::remove(counter), "reset provider counter");
        write(script, pages);
        const int before = reads;
        refresh->click();
        check(reads == before + 1, "one history request per refresh");
        waitIdle(wallet);
        check(!wallet.busy() && calls(counter) == expected, "page count and termination");
    };
    // Two 24-block jumps. The last, stalled page repeats instead of reaching the tip.
    reload({summary(34, 106, false), summary(58, 106, false)}, 3);
    check(status->text().contains("34 / 106") && visible(500, 'a'), "last good view during paging");
    reload({summary(58, 106, false)}, 1);
    check(status->text().contains("58 / 106") && visible(500, 'a'), "no spin on a stalled page");
    reload({QByteArray("{")}, 1);
    check(status->text().contains("interrupted") && visible(500, 'a'), "truncated provider reply");
    // A resumed read reaches a different complete snapshot. The next normal refresh
    // consumes it. Neither the old row nor the old balance is allowed to stick.
    auto next = summary(106, 106, true);
    next.replace("500", "913").replace(QByteArray(64, 'a'), QByteArray(64, 'b'));
    reload({summary(82, 106, false), next}, 2);
    check(status->text().contains("82 / 106") && visible(500, 'a'), "retained until next complete answer");
    reload({next}, 1);
    check(visible(913, 'b') && !status->text().contains("could not refresh"), "complete replacement");
    auto cleared = QJsonDocument::fromJson(next).object();
    auto page = cleared["summary"].toObject();
    page["available_atomic"] = "0";
    page["entries"] = QJsonArray{};
    cleared["summary"] = page;
    reload({QJsonDocument(cleared).toJson(QJsonDocument::Compact)}, 1);
    check(table->rowCount() == 0 && !empty->isHidden()
          && balance->text() == pgn::wallet::formatAtomicPgn(0) + " PGN", "valid empty snapshot");
    if (failures) return 1;
    std::cout << "ARB4 OK partial stalled interrupted resumed replaced cleared" << std::endl;
}
'''


class HistoryDuringReading(unittest.TestCase):
    def test_interrupted_then_replaced(self):
        fixture = (TESTS / "light_wallet_reading_test.cpp").read_text(encoding="utf-8")
        provider, marker, _ = fixture.partition("int main(")
        self.assertTrue(marker)
        code = (ROOT / "src/ui/wallet_core_view.cpp").read_text(encoding="utf-8")
        # Carry the actual panel and Light factory verbatim, omitting only the
        # separate full-node constructor and neighboring full-node window.
        panel = code[code.index("class WalletAccountPanel final:"):code.index(" explicit WalletAccountPanel(")]
        panel += code[code.index(" WalletAccountPanel(WalletAccountRequest"):code.index("class WalletCoreView final")]
        factory = code[code.index("QWidget* createLightWalletAccountView("):code.index("bool showProtectedWalletReceive(")]
        money = [ROOT / "src/wallet/exact_rpc_money.cpp", CORE / "pgn/exact_amount.cpp"]
        lib = CORE / "univalue/lib"
        money += [lib / f"univalue{suffix}.cpp" for suffix in ("", "_get", "_read", "_write")]
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            source = directory / "ARB4.cpp"
            source.write_text(provider + HEADERS + panel + "\n}\n" + factory + PROBE, encoding="utf-8")
            exe, env = build(source, directory, includes=[CORE / "univalue/include", lib], extra=money)
            result = subprocess.run([exe], cwd=directory, env=env, capture_output=True,
                                    timeout=90, text=True, errors="replace")
            self.assertEqual(result.returncode, 0, result.stderr[-1600:])
            self.assertIn("ARB4 OK partial stalled interrupted resumed replaced cleared", result.stdout)


if __name__ == "__main__":
    unittest.main()
