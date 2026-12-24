#pragma once

// An Excel workbook (.xlsx) made from the CSV rows an export already writes: write the CSV into this device, then finish().
// Excel keeps 15 digits of a number: a longer one is stored as text, so that a prime is never rounded. Nothing waits in
// memory. What a sheet cannot hold throws, and the file is then not saved.

#include "diagnostics/zip_archive.h"

#include <QIODevice>
#include <QString>

#include <algorithm>
#include <stdexcept>

namespace pgn::ui {

class XlsxFile final : public QIODevice {
public:
    static constexpr int MostRows = 1048576, MostCharacters = 32767;  // of a sheet and of a cell, set by Excel

    XlsxFile(QIODevice& out, const QString& sheet) : zip_(out), sheet_(sheetName(sheet))
    {
        open(QIODevice::WriteOnly | QIODevice::Unbuffered);
        zip_.begin(QStringLiteral("xl/worksheets/sheet1.xml"));
        xml_ = QByteArray(Head) + "<worksheet xmlns=\"" + Main + "\"><sheetViews><sheetView workbookViewId=\"0\">"
               "<pane ySplit=\"1\" topLeftCell=\"A2\" activePane=\"bottomLeft\" state=\"frozen\"/></sheetView></sheetViews>"
               "<sheetFormatPr defaultColWidth=\"24\" defaultRowHeight=\"15\"/><sheetData>";
    }
    bool isSequential() const override { return true; }

    void finish()
    {
        if (column_ || !cell_.isEmpty()) endRow();
        // Without the last line, Excel puts a warning on every number kept as text.
        zip_.write(xml_ + "</sheetData><ignoredErrors><ignoredError sqref=\"A1:XFD1048576\" numberStoredAsText=\"1\"/></ignoredErrors></worksheet>");
        zip_.end();
        const auto part = [this](const char* name, const QByteArray& xml) {
            zip_.begin(QString::fromLatin1(name));
            zip_.write(Head + xml);
            zip_.end();
        };
        const QByteArray package = "http://schemas.openxmlformats.org/package/2006/", type = "application/vnd.openxmlformats-officedocument.spreadsheetml.";
        part("xl/workbook.xml", QByteArray("<workbook xmlns=\"") + Main + "\" xmlns:r=\"" + Links + "\"><bookViews><workbookView/></bookViews><sheets><sheet name=\"" +
                                    escaped(sheet_.toUtf8()) + "\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>");
        part("xl/_rels/workbook.xml.rels", "<Relationships xmlns=\"" + package + "relationships\"><Relationship Id=\"rId1\" Type=\"" + Links +
                                               "/worksheet\" Target=\"worksheets/sheet1.xml\"/></Relationships>");
        part("_rels/.rels", "<Relationships xmlns=\"" + package + "relationships\"><Relationship Id=\"rId1\" Type=\"" + Links +
                                "/officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>");
        part("[Content_Types].xml", "<Types xmlns=\"" + package + "content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
                                    "<Override PartName=\"/xl/workbook.xml\" ContentType=\"" + type + "sheet.main+xml\"/>"
                                    "<Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"" + type + "worksheet+xml\"/></Types>");
        zip_.finish();
    }

    // Excel refuses a longer name and these signs.
    static QString sheetName(QString name)
    {
        for (auto& sign : name)
            if (QStringLiteral("[]:*?/\\'").contains(sign) || sign < QChar(' ')) sign = QLatin1Char('-');
        name = name.left(31).trimmed();
        return name.isEmpty() ? QStringLiteral("Export") : name;
    }
    // A plain decimal that Excel keeps whole.
    static bool number(const QByteArray& cell)
    {
        const qsizetype first = cell.startsWith('-') ? 1 : 0;
        const auto dot = cell.indexOf('.');
        const auto whole = cell.mid(first, dot < 0 ? -1 : dot - first), rest = dot < 0 ? QByteArray("0") : cell.mid(dot + 1);
        const auto digits = [](const QByteArray& text) { return !text.isEmpty() && std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; }); };
        if (!digits(whole) || !digits(rest) || (whole.size() > 1 && whole.startsWith('0'))) return false;
        auto all = whole + (dot < 0 ? QByteArray{} : rest);
        qsizetype zeros = 0;
        while (zeros < all.size() && all.at(zeros) == '0') ++zeros;
        return all.size() - zeros <= 15;
    }

protected:
    qint64 readData(char*, qint64) override { return -1; }
    qint64 writeData(const char* data, qint64 size) override
    {
        for (qint64 i = 0; i < size; ++i) {
            const char c = data[i];
            if (quoted_) {
                if (c == '"') quoted_ = false, closed_ = true;
                else cell_ += c;
                continue;
            }
            if (c == '"') {
                if (closed_) cell_ += c;  // two quotes in a row are one, written
                quoted_ = true;
            } else if (c == ',') endCell();
            else if (c == '\n') endRow();
            else if (c != '\r') cell_ += c;
            closed_ = false;
        }
        return size;
    }

private:
    static constexpr auto Head = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n";
    static constexpr auto Main = "http://schemas.openxmlformats.org/spreadsheetml/2006/main";
    static constexpr auto Links = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";

    static QByteArray escaped(const QByteArray& text)
    {
        QByteArray out;
        out.reserve(text.size());
        for (const char c : text) {
            if (c == '&') out += "&amp;";
            else if (c == '<') out += "&lt;";
            else if (c == '>') out += "&gt;";
            else if (c == '"') out += "&quot;";
            else if (uchar(c) < 0x20 && c != '\t' && c != '\n') out += "_x00" + QByteArray(1, c).toHex().toUpper() + '_';  // as Excel writes them
            else out += c;
        }
        return out;
    }
    void endCell()
    {
        if (!column_) {
            if (++row_ > MostRows) throw std::runtime_error("an Excel sheet holds 1,048,576 rows and this list has more: save it as CSV");
            xml_ += "<row r=\"" + QByteArray::number(row_) + "\">";
        }
        ++column_;
        if (cell_.size() > MostCharacters && QString::fromUtf8(cell_).size() > MostCharacters)
            throw std::runtime_error("an Excel cell holds 32,767 characters and a value of this list has more: save it as CSV");
        if (!cell_.isEmpty()) {
            QByteArray place;
            for (int n = column_; n; n = (n - 1) / 26) place.prepend(char('A' + (n - 1) % 26));
            xml_ += "<c r=\"" + place + QByteArray::number(row_);
            if (row_ > 1 && number(cell_)) xml_ += "\"><v>" + cell_ + "</v></c>";
            else xml_ += "\" t=\"inlineStr\"><is><t xml:space=\"preserve\">" + escaped(cell_) + "</t></is></c>";
        }
        cell_.clear();
    }
    void endRow()
    {
        endCell();
        xml_ += "</row>";
        column_ = 0;
        if (xml_.size() < 1 << 16) return;
        zip_.write(xml_);
        xml_.clear();
    }

    diagnostics::ZipStream zip_;
    QString sheet_;
    QByteArray xml_, cell_;
    int row_ = 0, column_ = 0;
    bool quoted_ = false, closed_ = false;
};

}  // namespace pgn::ui
