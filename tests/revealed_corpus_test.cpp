#include "wallet/revealed_corpus.h"

#include <QCoreApplication>
#include <QTemporaryDir>

#include <iostream>
#include <stdexcept>

using namespace pgn::wallet;

namespace {
const QString genesis(64, 'a');

void require(bool ok, const char* why)
{
    if (!ok) throw std::runtime_error(why);
}

QString hex(int n, char fill)
{
    auto text = QString::number(n, 16);
    return QString(64 - text.size(), fill) + text;
}

QJsonObject page(int offset, int rows, const QString& tip, int waiting = 0)
{
    QJsonArray leases, reports, audits;
    const int total = rows + waiting;
    for (int i = offset; i < std::min(total, offset + 100); ++i) {
        const auto id = hex(i + 1, '0');  // Zero padding keeps ids unique (a 'c' fill would make 0xc and 0xcc equal).
        const bool audited = i >= waiting;
        QJsonObject lease{{"request", id}, {"start", QString::number(1000000 + i * 1000)}, {"end", QString::number(1001000 + i * 1000)}};
        if (audited) { lease.insert("state", "audits_passed"); lease.insert("settlement_height", 90); }
        leases.append(lease);
        reports.append(QJsonObject{{"request_id", id}, {"report_root", hex(i + 1, 'd')}, {"block", hex(i + 1, 'e')}, {"height", 90},
                                   {"commitment_height", 80}});
        audits.append(QJsonObject{{"request_id", id}, {"audited", audited},
                                  {"jobs", QJsonArray{QJsonObject{{"slot", 0}, {"state", "passed"}, {"actor", "0014aa"}},
                                                      QJsonObject{{"slot", 1}, {"state", audited ? "passed" : "assigned"}, {"actor", "0014bb"}}}}});
    }
    QJsonObject state{{"genesis", genesis}, {"bestblockhash", tip}, {"height", 100}, {"leases", leases}, {"active_lease_count", total}};
    return {{"schema", "PGN_WORK_VIEW_V1"}, {"kind", "tickets"}, {"offset", offset}, {"limit", 100},
            {"state", state}, {"reports", reports}, {"audits", audits}};
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try {
        QTemporaryDir root;
        require(root.isValid(), "No temporary folder");
        const auto folder = root.filePath("corpus");
        const RevealedCorpusPaths paths{folder};
        require(readRevealedCorpus(folder, genesis).isEmpty(), "A corpus was invented before any build");

        // Build: every revealed report line by line, with a manifest at one tip.
        QJsonObject manifest;
        QString error = "no reply";
        qint64 lastRead = 0, lastTotal = 0;
        RevealedCorpusBuild::start(folder, genesis, [](int offset, DisclosedPageReply reply) { reply(page(offset, 230, hex(1, 'b'), 5), {}); },
            [&](qint64 read, qint64 total) { lastRead = read; lastTotal = total; },
            [&](QJsonObject value, QString why) { manifest = value; error = why; });
        require(error.isEmpty(), "A coherent chain did not build a corpus");
        require(manifest.value("rows").toInteger() == 230 && manifest.value("height").toInteger() == 100 &&
                    manifest.value("bestblockhash") == hex(1, 'b'),
                "The manifest does not describe the chain read");
        require(lastRead == 235 && lastTotal == 235, "Progress did not reach the end");
        QFile data(paths.data());
        require(data.open(QIODevice::ReadOnly), "The corpus file is missing");
        const auto lines = data.readAll().split('\n');
        require(lines.size() == 231 && lines.last().isEmpty(), "One line per revealed report expected");
        const auto first = QJsonDocument::fromJson(lines[0]).object();
        require(first.value("audit").toObject().value("jobs").toArray().size() == 2 && first.contains("lease") && first.contains("report"),
                "A corpus line lost its published records");
        require(manifest.value("bytes").toInteger() == data.size() && manifest.value("sha256").toString().size() == 64, "Size or digest missing");
        data.close();
        require(readRevealedCorpus(folder, genesis) == manifest, "The installed corpus is not found again");
        require(readRevealedCorpus(folder, QString(64, 'f')).isEmpty(), "A corpus of another chain was accepted");
        require(!QFileInfo::exists(paths.part()), "The partial file was left behind");

        // Cancel: the partial file goes, the installed corpus stays.
        std::shared_ptr<RevealedCorpusBuild> build;
        DisclosedPageReply held;
        build = RevealedCorpusBuild::start(folder, genesis, [&](int, DisclosedPageReply reply) { held = std::move(reply); },
            {}, [&](QJsonObject, QString why) { error = why; });
        require(held && QFileInfo::exists(paths.part()), "The build did not start");
        build->cancel();
        auto reply = std::move(held);
        reply(page(0, 230, hex(1, 'b')), {});
        require(error == "cancelled" && !QFileInfo::exists(paths.part()), "Cancel left a partial file");
        require(!readRevealedCorpus(folder, genesis).isEmpty(), "Cancel damaged the installed corpus");

        // A tip that keeps moving gives up and keeps nothing partial.
        int reads = 0;
        RevealedCorpusBuild::start(folder, genesis, [&](int offset, DisclosedPageReply reply) { reply(page(offset, 230, hex(++reads, 'b')), {}); },
            {}, [&](QJsonObject, QString why) { error = why; });
        require(error == "The chain moved during the read" && !QFileInfo::exists(paths.part()), "A moving tip was installed");

        // Delete removes only the corpus files.
        QFile keep(QDir(folder).filePath("other-archive.sqlite"));
        require(keep.open(QIODevice::WriteOnly) && keep.write("x") == 1, "Fixture file not written");
        keep.close();
        require(removeRevealedCorpus(folder), "The corpus could not be removed");
        require(readRevealedCorpus(folder, genesis).isEmpty() && !QFileInfo::exists(paths.data()), "The corpus survived its removal");
        require(QFileInfo::exists(keep.fileName()), "Removal touched another file");
    } catch (const std::exception& failure) {
        std::cerr << "FAIL revealed corpus: " << failure.what() << "\n";
        return 1;
    }
    std::cout << "PASS revealed corpus: built from the node's own pages at one tip, size and digest in its manifest, "
                 "cancel and delete remove only the corpus\n";
    return 0;
}
