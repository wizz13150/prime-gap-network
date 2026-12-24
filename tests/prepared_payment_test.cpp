#include "wallet_fake.h"
#include <QFile>
#include <iostream>
#include <stdexcept>

// The fee read in a prepared payment. With a file of lines "fee payment" made from the blocks of the real chain, the same
// reading must give the fee that PGN Core gives.
static void need(bool good, const char* what) { if (!good) throw std::runtime_error(what); }

int main(int argc, char** argv)
{
    using pgn::wallet::preparedFee;
    try {
        int real = 0;
        FakeCore core;
        core.reward = 700;
        const auto coin = [](int at) { return QJsonObject{{"txid", QString(64, 'a')}, {"vout", at}}; };
        FakeCore::Draft draft{{{"one", 5000}, {"two", 12}}, 15300, {coin(2), coin(0), coin(1)}};
        const auto text = core.preparedText(draft);
        need(preparedFee(text) == 15300, "the fee of a payment of three coins");
        core.hiddenFee = 5000;
        need(preparedFee(core.preparedText(draft)) == 20300, "a node that announces less is found out");
        core.hiddenFee = 0;
        core.reward = 3000000; // the first transaction of a very full block
        need(preparedFee(core.preparedText(draft)) == 15300, "a coin of a very full block");

        const auto bytes = QByteArray::fromBase64(text.toLatin1());
        for (qsizetype size = 0; size < bytes.size() - 3; ++size) // the three empty groups of the outputs are not read
            need(!preparedFee(QString::fromLatin1(bytes.first(size).toBase64())), "a payment cut short has no fee");
        int accepted = 0;
        const auto start = bytes.indexOf("height") - 42, end = bytes.lastIndexOf('r');
        for (auto at = start; at < end; ++at) { // whatever changes in the transaction a coin comes from, its name is no longer the same
            auto altered = bytes;
            altered[at] = char(altered[at] ^ 1);
            accepted += preparedFee(QString::fromLatin1(altered.toBase64())).has_value();
        }
        need(accepted == 0, "an altered reward is never counted");
        need(!preparedFee({}) && !preparedFee("cHNidP8=") && !preparedFee("not a payment") && !preparedFee(text + "?"), "nothing is guessed");

        if (argc > 1) {
            QFile file(QString::fromLocal8Bit(argv[1]));
            need(file.open(QIODevice::ReadOnly), "the payments of the real chain");
            while (!file.atEnd()) {
                const auto line = file.readLine().trimmed().split(' ');
                need(line.size() == 2 && preparedFee(QString::fromLatin1(line[1])) == line[0].toLongLong(), "a payment of the real chain has another fee");
                ++real;
            }
        }
        std::cout << "PASS prepared payment: cut at each of " << bytes.size() << " bytes, altered at " << end - start << " places, " << real << " payments of the real chain\n";
    } catch (const std::exception& error) { std::cerr << "FAIL " << error.what() << '\n'; return 1; }
}
