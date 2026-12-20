#pragma once
#include <QRegularExpression>
#include <QString>
namespace pgn::ui {
// Robert (13 Dec 2026): the table shows where a range starts, in scientific notation, rather than the whole interval;
// the exact interval stays in the tooltip. Every significant digit up to ten is kept, so neighbouring ranges stay apart.
inline QString ticketRangeStartText(const QString& start){
    QString digits=start.trimmed();static const QRegularExpression whole("^[0-9]{7,}$");if(!whole.match(digits).hasMatch())return digits;
    const int exponent=int(digits.size())-1;QString mantissa=digits.left(10);while(mantissa.size()>1&&mantissa.endsWith(u'0'))mantissa.chop(1);
    static const QRegularExpression nonZero("[1-9]");const bool cut=digits.mid(mantissa.size()).contains(nonZero);
    return (cut?QStringLiteral("~"):QString())+mantissa.left(1)+(mantissa.size()>1?"."+mantissa.mid(1):QString())+"e"+QString::number(exponent);
}
}
