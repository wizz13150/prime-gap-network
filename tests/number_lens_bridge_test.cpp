#include "ui/number_lens_bridge.h"

#include <QCoreApplication>
#include <QFile>

#include <iostream>
#include <stdexcept>

using namespace pgn::ui::number_lens;

namespace {
void require(bool ok, const char* why)
{
    if (!ok) throw std::runtime_error(why);
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try {
        const QByteArray page = QByteArrayLiteral(
            "<html><body><a href=\"https://doi.org/10.1/x?a=1&amp;b=2\">paper</a>"
            "<script type=\"application/json\" id=\"lens-data\">{\"volumes\":[\"<a href=\\\"https://arxiv.org/abs/1\\\">v<\\/a>\"],"
            "\"exports\":{\"firsts-csv\":[\"firsts.csv\",\"text/csv\",\"\\\"Gap\\\"\\r\\n\"],"
            "\"evil\":[\"../escape.csv\",\"text/csv\",\"x\"],\"odd\":[\"run.exe\",\"application/octet-stream\",\"x\"]}}"
            "</script><script>var x=1;</script></body></html>");
        const auto data = pageData(page);
        require(!data.isEmpty(), "The page data block was not found");
        const auto file = pageExport(data, "firsts-csv");
        require(file && file->fileName == "firsts.csv" && file->bytes == "\"Gap\"\r\n", "A page export was not returned exactly");
        require(!pageExport(data, "evil"), "A path escaping its folder was accepted");
        require(!pageExport(data, "odd"), "An executable export was accepted");
        require(!pageExport(data, "missing"), "An unknown export was accepted");
        require(!pageExport(data, "../firsts-csv"), "A malformed key was accepted");
        require(pageData("<html>no data</html>").isEmpty(), "Data was invented for a page without it");
        // A list of the page comes in several messages; two lists at once do not mix.
        PageLists lists;
        const auto part = [](const char* event, bool first, bool last, const QJsonArray& rows, int count, int op = 1) {
            return QJsonObject{{"event", event}, {"key", "k"}, {"first", first}, {"last", last}, {"rows", rows}, {"count", count}, {"op", op}};
        };
        require(!lists.take(part("export-selection", true, false, {}, 0)) && !lists.take(part("surprise", true, false, {9}, 0)) &&
                    !lists.take(part("export-selection", false, false, {1, 2}, 3)),
                "A list was taken before its end");
        const auto list = lists.take(part("export-selection", false, true, {3}, 3));
        require(list && !list->missing && list->rows == QJsonArray{1, 2, 3} && list->head.value("key") == "k", "A list is not whole");
        lists.take(part("export-selection", true, false, {}, 0));
        require(lists.take(part("export-selection", false, true, {3}, 3))->missing, "A list without one of its parts passed for a whole one");

        // A page out of sight for hours leaves one reading of each sort, the last one. Every file asked waits, and its lists whole.
        HiddenQuestions hidden;
        for (int hour = 0; hour < 1000; ++hour) {
            hidden.keep({{"event", "nulls-table"}, {"key", QString::number(hour)}});
            hidden.keep({{"event", "refresh-extremes"}, {"force", hour == 0}});
        }
        for (int n = 0; n < 2; ++n) {
            hidden.keep(part("export-selection", true, false, {}, 0));
            hidden.keep({{"event", "export"}, {"key", n ? "published-csv" : "disclosures-csv"}});
            hidden.keep(part("export-selection", false, false, {n, 2}, 3));
            hidden.keep(part("export-selection", false, true, {3}, 3));
        }
        const auto waiting = hidden.take();
        require(waiting.size() == 10 && waiting[0].value("key") == "999" && waiting[1].value("force").toBool(), "The questions of a hidden page pile up, or the last one is lost");
        require(waiting[3].value("key") == "disclosures-csv" && waiting[7].value("key") == "published-csv", "A file asked while hidden is lost for another one");
        QList<QJsonArray> back;
        for (const auto& message : waiting)
            if (message.contains("rows"))
                if (const auto whole = lists.take(message); whole && !whole->missing) back.append(whole->rows);
        require(back == QList<QJsonArray>{{0, 2, 3}, {1, 2, 3}}, "Two lists asked while hidden do not both come back whole");
        require(hidden.take().isEmpty(), "A question of a hidden page is asked twice");

        // The memory of a hidden page has a limit: what does not fit is refused once, whole, and the rest stays.
        using Kept = HiddenQuestions::Kept;
        HiddenQuestions small(2000);
        const QJsonArray big{QString(900, 'x')};
        require(small.keep({{"event", "export"}, {"key", "disclosures-csv"}}) == Kept::Yes, "A small question is refused");
        require(small.keep(part("export-selection", true, false, {}, 0)) == Kept::Yes && small.keep(part("export-selection", false, false, big, 2)) == Kept::Yes &&
                    small.keep(part("export-selection", false, false, big, 2)) == Kept::Full && small.keep(part("export-selection", false, true, big, 2)) == Kept::Dropped,
                "The memory of a hidden page has no limit, or its refusal is not said once");
        require(small.keep({{"event", "refresh-extremes"}, {"text", QString(1990, 'x')}}) == Kept::Yes, "A full memory stops the readings of a hidden page");
        const auto left = small.take();
        require(left.size() == 2 && left[0].value("key") == "disclosures-csv", "A part of a refused list stays, or another question leaves with it");
        require(small.keep(part("export-selection", true, true, big, 1)) == Kept::Yes, "A list is refused after the memory is free again");
        // The tab is left after the first words of another list: what is refused is that one, not the one that waits already.
        require(small.keep(part("export-selection", false, false, big, 9, 2)) == Kept::Full && small.keep(part("export-selection", false, true, big, 9, 2)) == Kept::Dropped, "A list whose first part was read already has no limit");
        const auto older = small.take();
        require(older.size() == 1 && older[0].value("op") == 1, "The refusal of a list takes away another one");

        require(explorerSelect("C:\\Dupont, Marie\\gaps.csv") == "/select,\"C:\\Dupont, Marie\\gaps.csv\"", "A comma in the path would cut it for Explorer");

        require(pageLink(page, "https://doi.org/10.1/x?a=1&b=2").has_value(), "A link written in the page was refused");
        require(pageLink(page, "https://arxiv.org/abs/1").has_value(), "A link written in a volume was refused");
        require(!pageLink(page, "https://arxiv.org/abs/2"), "A link absent from the page was accepted");
        require(!pageLink(page, "http://doi.org/10.1/x?a=1&b=2"), "A plain http link was accepted");
        require(!pageLink(page, "https://user@doi.org/10.1/x"), "A link with credentials was accepted");
        require(!pageLink(page, "javascript:alert(1)"), "A script link was accepted");
        require(!pageLink(page, QString(3000, 'a')), "An oversized link was accepted");

        // A packet of any size reaches the page whole, letters of two halves included (25 Dec 2026: 540 KB were refused).
        {
            const QString letter = QString::fromUcs4(U"\U0001D11E");
            require(lensCalls({{"channel", "merits"}}) == QStringList{"window.pgnNumberLensApply?.({\"channel\":\"merits\"});"}, "A short packet no longer leaves in one call");
            for (const int count : {4, 5, 700, 300000}) {
                const QJsonObject packet{{"channel", "merits"}, {"points", QString("a\"\\") + letter.repeated(count)}};
                const auto calls = lensCalls(packet, count == 300000 ? 256 * 1024 : 7);
                require(calls.size() > 1, "A long packet leaves in one call");
                QString whole;
                for (const auto& call : calls) {
                    static const QRegularExpression shape(QStringLiteral("\\Awindow\\.pgnNumberLensPart\\?\\.\\((.*)\\[0\\],([0-9]+),([0-9]+)\\);\\z"), QRegularExpression::DotMatchesEverythingOption);
                    const auto match = shape.match(call);
                    require(match.hasMatch() && match.captured(2).toLongLong() == whole.size(), "A part does not say where it goes");
                    whole += QJsonDocument::fromJson(match.captured(1).toUtf8()).array().at(0).toString();
                    require(match.captured(3).toLongLong() >= whole.size(), "A part goes past the end");
                }
                require(QJsonDocument::fromJson(whole.toUtf8()).object() == packet, "The parts do not give the packet back");
            }
        }

        // The shipped page: every export and every external link it offers must work.
        if (argc > 1) {
            QFile asset(QString::fromLocal8Bit(argv[1]));
            require(asset.open(QIODevice::ReadOnly), "The shipped page could not be read");
            const auto html = asset.readAll();
            const auto shipped = pageData(html);
            require(!shipped.isEmpty(), "The shipped page has no data block");
            const auto exports = shipped.value("exports").toObject();
            for (auto it = exports.begin(); it != exports.end(); ++it)
                require(pageExport(shipped, it.key()).has_value(), "A shipped export cannot be written by the host");
            static const QRegularExpression links(QStringLiteral("href=\\\\?\"(https://[^\"\\\\]+)\\\\?\""));
            int count = 0;
            for (auto match = links.globalMatch(QString::fromUtf8(html)); match.hasNext();) {
                auto link = match.next().captured(1);
                link.replace(QStringLiteral("&amp;"), QStringLiteral("&"));
                require(pageLink(html, link).has_value(), "A shipped external link cannot be opened");
                ++count;
            }
            require(count > 10, "The shipped page lost its references");
        }
    } catch (const std::exception& failure) {
        std::cerr << "FAIL number lens bridge: " << failure.what() << "\n";
        return 1;
    }
    std::cout << "PASS number lens bridge: page exports written by the host, only links written in the page open\n";
    return 0;
}
