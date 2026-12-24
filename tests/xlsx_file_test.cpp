#include "ui/xlsx_file.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QFile>

#include <iostream>

namespace {
void require(bool ok, const char* why) { if (!ok) throw std::runtime_error(why); }
QByteArray book(const QList<QByteArray>& parts)
{
    QBuffer out;
    out.open(QIODevice::WriteOnly);
    pgn::ui::XlsxFile file(out, "a/b [c]");
    for (const auto& part : parts) file.write(part);
    file.finish();
    return out.data();
}
QString refused(const QList<QByteArray>& parts)
{
    try { book(parts); } catch (const std::exception& why) { return why.what(); }
    return {};
}
}

// With a path, also saves the sample there, to open it with another program.
int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try {
        using pgn::ui::XlsxFile;
        for (const auto* yes : {"0", "12", "-3", "20.1234", "0.000001", "123456789012345"}) require(XlsxFile::number(yes), yes);
        for (const auto* no : {"", "-", "1234567890123456", "007", "1.", ".5", "1e5", "12 ", "1.234567890123456", "ab"}) require(!XlsxFile::number(no), no);
        const QByteArray prime(400, '7');
        const auto file = book({"\"Lower prime\",Gap,\"Mer", "it\",Note\r\n\"" + prime + "\",\"1550\",\"20.1234\",\"a \"\"b\"\", <c> & d\"\r\n",
                                "148000000000000000003,,1,x\nlast,2"});
        const auto parts = pgn::diagnostics::readZipArchive(file);
        require(parts.size() == 5, "The workbook has not its five parts");
        const auto sheet = parts.at(0).data;
        const auto text = [](const QByteArray& value) { return "t=\"inlineStr\"><is><t xml:space=\"preserve\">" + value + "</t></is></c>"; };
        require(sheet.contains("<c r=\"A2\" " + text(prime)) && sheet.contains("<c r=\"A3\" " + text("148000000000000000003")), "A long number is not text");
        require(sheet.contains("<c r=\"B2\"><v>1550</v></c><c r=\"C2\"><v>20.1234</v></c>"), "A short number is not a number");
        require(sheet.contains("<c r=\"D2\" " + text("a &quot;b&quot;, &lt;c&gt; &amp; d")), "A quoted cell was changed");
        require(sheet.contains("</c><c r=\"C3\"><v>1</v>") && !sheet.contains("B3"), "An empty cell moved the others");
        require(sheet.contains("<c r=\"B4\"><v>2</v></c></row></sheetData>"), "The last line without an end was lost");
        require(sheet.contains("state=\"frozen\""), "The titles are not frozen");
        require(parts.at(1).data.contains("name=\"a-b -c-\"") && XlsxFile::sheetName(QString(40, 'x')).size() == 31, "Excel refuses the name of the sheet");
        require(refused({QByteArray(32767, '1')}).isEmpty() && refused({QByteArray(32768, '1')}).contains("save it as CSV"), "The limit of a cell is wrong");
        const auto rows = QByteArray("1\n").repeated(XlsxFile::MostRows);
        require(refused({rows}).isEmpty() && refused({rows, "1\n"}).contains("save it as CSV"), "The limit of a sheet is wrong");
        if (argc > 1) {
            QFile out(QString::fromLocal8Bit(argv[1]));
            require(out.open(QIODevice::WriteOnly) && out.write(file) == file.size(), "The sample was not saved");
        }
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
    std::cout << "PASS: long numbers as text, short ones as numbers, quoted cells, frozen titles, the limits of Excel\n";
    return 0;
}
