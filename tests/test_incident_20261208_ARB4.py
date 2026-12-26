"""ARB4. Real Light wallet process handling and the Qt History and Balances widgets."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from incident_mode_view import wallet_linker_inputs
from incident_native import TESTS, build

HEADERS = r'''
#include <QtWidgets/QtWidgets>
#include <QSettings>
#include <QTextDocumentFragment>
#include <memory>
#include "ui/wallet_account_panel.h"
#include "ui/wallet_history_view.h"
#include "wallet/currency_units.h"
#include "wallet/exact_rpc_money.h"

namespace pgn::ui {
// No metrics provider. Only the unrelated network chart is replaced by a blank widget.
QWidget* createNetworkMetricsView(NetworkMetricsHub*) { return new QWidget; }
} // namespace pgn::ui
'''

PROBE = r'''
int main(int argc, char** argv) {
    if (argc > 1 && QByteArray(argv[1]) == "--wallet") return runFakeWalletWorker();
    QTemporaryDir dir;
    if (!dir.isValid()) return 2;
    qputenv("PGN_HORIZON_HOME", dir.filePath("home").toUtf8());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    QApplication app(argc, argv);
    app.setOrganizationName("PGN ARB4");
    if (!stageFakeWalletWorker(dir)) return 2;
    const auto script = dir.filePath("pages.txt"), counter = dir.filePath("calls.txt");
    pgn::app::HorizonLightWallet wallet(nullptr, dir.path(), dir.path(), QString(64, '0'),
                                        fakeWalletEnvironment(script, counter));
    int reads = 0;
    int historyPageSize = 100;
    write(script, {summary(10, 10, true)});
    auto panel = std::make_unique<pgn::ui::WalletAccountPanel>(
        [&](const QString& method, const QJsonArray& args, auto done) {
            if (method == "listtransactions") {
                ++reads;
                check(args == pgn::ui::walletHistoryParameters(0, historyPageSize), "the normal history request");
            }
            wallet.request(method, args, std::move(done));
        }, [] { return true; }, nullptr, false, true, nullptr);
    QTimer::singleShot(0, panel.get(), [view = panel.get()] { view->refreshWallet(); });
    auto* balance = panel->findChild<QLabel*>("pgn-wallet-balance-available");
    auto* table = panel->findChild<QTableWidget*>("pgn-wallet-transactions");
    auto* status = panel->findChild<QLabel*>("pgn-wallet-history-status");
    auto* empty = panel->findChild<QLabel*>("pgn-wallet-history-empty");
    QPushButton* refresh = nullptr;
    for (auto* button : panel->findChildren<QPushButton*>())
        if (button->objectName() == "pgn-wallet-refresh") refresh = button;
    if (!balance || !table || !status || !empty || !refresh) return 3;
    const auto balanceText = [&] { return QTextDocumentFragment::fromHtml(balance->text()).toPlainText(); };
    auto visible = [&](qint64 amount, QChar id) {
        const auto money = pgn::wallet::formatAtomicPgn(amount);
        return balanceText() == money + " PGN" && table->rowCount() == 1
            && table->item(0, 0) && table->item(0, 0)->toolTip().contains(QString(64, id))
            && table->item(0, 3) && table->item(0, 3)->text() == "+" + money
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
    // Retry the whole history after a complete snapshot was retained.
    historyPageSize = 200;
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
          && balanceText() == pgn::wallet::formatAtomicPgn(0) + " PGN", "valid empty snapshot");
    if (failures) return 1;
    std::cout << "ARB4 OK partial stalled interrupted resumed replaced cleared" << std::endl;
}
'''


def probe_source():
    fixture = (TESTS / "light_wallet_reading_test.cpp").read_text(encoding="utf-8")
    provider, marker, _ = fixture.partition("int main(")
    if not marker:
        raise ValueError("Missing Light wallet provider fixture")
    return provider + HEADERS + PROBE


class HistoryDuringReading(unittest.TestCase):
    def test_interrupted_then_replaced(self):
        fixture = (TESTS / "light_wallet_reading_test.cpp").read_text(encoding="utf-8")
        provider, marker, _ = fixture.partition("int main(")
        self.assertTrue(marker)
        wallet_pages = [ROOT / "src/ui" / name for name in (
            "wallet_account_panel.cpp", "wallet_contacts.cpp", "wallet_payees.cpp",
            "wallet_send_page.cpp", "wallet_speed_up.cpp", "wallet_flow.cpp", "wallet_earnings.cpp",
        )]
        wallet_state = [ROOT / "src/wallet" / name for name in ("address_book.cpp", "payment_journal.cpp")]
        money = [ROOT / "src/wallet/exact_rpc_money.cpp", CORE / "pgn/exact_amount.cpp"]
        lib = CORE / "univalue/lib"
        money += [lib / f"univalue{suffix}.cpp" for suffix in ("", "_get", "_read", "_write")]
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            source = directory / "ARB4.cpp"
            source.write_text(provider + HEADERS + PROBE, encoding="utf-8")
            exe, env = build(source, directory, includes=[CORE / "univalue/include", lib],
                             extra=[*wallet_pages, *wallet_state, *money, "-lsqlite3"])
            result = subprocess.run([exe], cwd=directory, env=env, capture_output=True,
                                    timeout=90, text=True, errors="replace")
            self.assertEqual(result.returncode, 0, result.stderr[-1600:])
            self.assertIn("ARB4 OK partial stalled interrupted resumed replaced cleared", result.stdout)


if __name__ == "__main__":
    unittest.main()
