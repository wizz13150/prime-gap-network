#include "wallet/known_neighbours.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <cstdio>

using pgn::wallet::KnownNeighbours;

static QJsonObject peer(const QString& address, qint64 since, bool inbound = false, qint64 height = 1338)
{
    return {{"addr", address}, {"conntime", since}, {"inbound", inbound}, {"pgn_announced_height", height}};
}

#define CHECK(condition) if (!(condition)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #condition); return 1; }

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir folder;
    const auto file = folder.filePath("neighbours.json");
    const QString home = "81.2.69.142:31569", six = "[2a02:1234:5678:8401:cd2b:da50:86f4:ee97]:31569";
    const auto open = [&](const QString& genesis = "g") { return KnownNeighbours(file, genesis, {home}); };

    auto node = open();
    CHECK(node.addresses().isEmpty());
    node.observe({peer("1.1.1.1:31569", 30), peer(six, 10), peer("2.2.2.2:52264", 5, true), peer("3.3.3.3:31569", 1, false, -1),
                  peer(home, 2), peer("127.0.0.1:31569", 3)});
    CHECK(node.addresses() == QStringList({six, "1.1.1.1:31569"})); // called by us, answering, oldest first
    CHECK(open().addresses() == node.addresses());
    CHECK(open("another chain").addresses().isEmpty());

    node.observe({});                                               // the cable is out: nothing is forgotten
    CHECK(open().addresses().size() == 2);
    node.observe({peer("4.4.4.4:31569", 50), peer("5.5.5.5:31569", 51), peer("6.6.6.6:31569", 52)});
    CHECK(open().addresses() == QStringList({"4.4.4.4:31569", "5.5.5.5:31569", "6.6.6.6:31569", six}));

    // One computer under the addresses it had these last days: one room, and the others keep theirs (ALEX, 29 Dec 2026).
    const auto temporary = [](const char* end) { return QString("[2a02:1234:5678:8401:%1]:31569").arg(end); };
    node.observe({peer(temporary("1:1:1:1"), 1), peer(temporary("2:2:2:2"), 2), peer(temporary("3:3:3:3"), 3),
                  peer("[2a02:1234:5678:8402::9]:31569", 4), peer("[2a01:e0a:1:2::3]:31569", 60), peer("4.4.4.9:31569", 61)});
    CHECK(open().addresses() == QStringList({temporary("1:1:1:1"), "[2a01:e0a:1:2::3]:31569", "4.4.4.9:31569", "5.5.5.5:31569"}));
    node.observe({peer("81.2.69.142:40000", 1), peer("10.0.0.2:31569", 2), peer("10.0.0.3:31569", 3), peer("[fd7a:115c:a1e0::1]:31569", 4),
                  peer("[fd7a:115c:a1e0::2]:31569", 5)});          // our own configured neighbour, then four computers at home
    CHECK(open().addresses() == QStringList({"10.0.0.2:31569", "10.0.0.3:31569", "[fd7a:115c:a1e0::1]:31569", "[fd7a:115c:a1e0::2]:31569"}));

    node.observe({peer("192.168.1.2:31569", 1), peer("192.168.1.3:31569", 2), peer("100.64.0.2:31569", 3), peer("100.64.0.3:31569", 4)});
    CHECK(open().addresses() == QStringList({"192.168.1.2:31569", "192.168.1.3:31569", "100.64.0.2:31569", "100.64.0.3:31569"}));

    QFile bad(file);
    // A list written by an earlier Beta is cleaned as it is read.
    CHECK(bad.open(QIODevice::WriteOnly));
    bad.write(QJsonDocument(QJsonObject{{"genesis", "g"}, {"addresses", QJsonArray{temporary("1:1:1:1"), temporary("2:2:2:2"), "7.7.7.7:31569"}}}).toJson());
    bad.close();
    CHECK(open().addresses() == QStringList({temporary("1:1:1:1"), "7.7.7.7:31569"}));
    CHECK(bad.open(QIODevice::WriteOnly));
    bad.write(R"({"genesis":"g","addresses":["7.7.7.7:31569 -rpcuser=x","host.example:31569","8.8.8.8","9.9.9.9:31569/x",7,"9.9.9.9:31569"]})");
    bad.close();
    CHECK(open().addresses() == QStringList({"9.9.9.9:31569"}));
    CHECK(bad.open(QIODevice::WriteOnly));
    bad.write("{");
    bad.close();
    CHECK(open().addresses().isEmpty());
    return 0;
}
