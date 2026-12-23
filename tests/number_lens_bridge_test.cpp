#include "ui/number_lens_bridge.h"

#include <QBuffer>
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
        // Workbench selection: the upper prime and the merit are computed by the host, every row is checked.
        QString why;
        const auto selectionCsv = [](const QJsonArray& rows, QString* why) {
            QBuffer out;
            out.open(QIODevice::WriteOnly);
            *why = writeSelectionCsv(rows, out);
            return why->isEmpty() ? std::optional<QByteArray>(out.data()) : std::nullopt;
        };
        const auto csv = selectionCsv(QJsonArray{QJsonArray{317, "997", "150249027458716157561", 1526}, QJsonArray{12, "108", "99999999999999999999", 2}}, &why);
        require(csv && csv->startsWith("block,report,lower_prime,upper_prime,gap,merit\n"), "The selection file has no header");
        require(csv->contains("317,997,150249027458716157561,150249027458716159087,1526,32.84"), "The upper prime or the merit of a gap is wrong");
        require(csv->contains("12,108,99999999999999999999,100000000000000000001,2,"), "A carry past the first digit was lost");
        const auto unplaced = selectionCsv(QJsonArray{QJsonArray{-1, "own", "7", 4}}, &why);
        require(unplaced && unplaced->contains("\n,own,7,11,4,"), "A gap of this computer, which has no block, was refused");
        require(!selectionCsv(QJsonArray{QJsonArray{1, "x", "-5", 2}}, &why), "A negative prime was accepted");
        require(!selectionCsv(QJsonArray{QJsonArray{1, "a,b", "7", 2}}, &why), "A comma in a report name was accepted");
        require(!selectionCsv(QJsonArray{QJsonArray{1.5, "a", "7", 2}}, &why), "A fractional block was accepted");
        require(!selectionCsv(QJsonArray{}, &why), "An empty selection was written");

        require(pageLink(page, "https://doi.org/10.1/x?a=1&b=2").has_value(), "A link written in the page was refused");
        require(pageLink(page, "https://arxiv.org/abs/1").has_value(), "A link written in a volume was refused");
        require(!pageLink(page, "https://arxiv.org/abs/2"), "A link absent from the page was accepted");
        require(!pageLink(page, "http://doi.org/10.1/x?a=1&b=2"), "A plain http link was accepted");
        require(!pageLink(page, "https://user@doi.org/10.1/x"), "A link with credentials was accepted");
        require(!pageLink(page, "javascript:alert(1)"), "A script link was accepted");
        require(!pageLink(page, QString(3000, 'a')), "An oversized link was accepted");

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
