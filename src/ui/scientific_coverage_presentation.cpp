#include "scientific_coverage_presentation.h"
#include <boost/multiprecision/cpp_int.hpp>
#include <QJsonArray>
#include <QJsonValue>
#include <QLocale>
#include <QRegularExpression>
#include <optional>

namespace pgn::ui {
namespace {
using Integer=boost::multiprecision::cpp_int;
std::optional<Integer> integer(const QJsonObject& value,const char* name){
 const auto raw=value.value(QLatin1String(name));
 if(!raw.isString())return std::nullopt;
 const auto text=raw.toString();
 static const QRegularExpression canonical(QStringLiteral("^(0|[1-9][0-9]*)$"));
 if(text.size()>512||!canonical.match(text).hasMatch())return std::nullopt;
 return Integer{text.toStdString()};
}
QString decimal(const Integer& value){return QString::fromStdString(value.str());}
// The issuer's next unissued tickets: canonical ticket numbers, strictly rising, none below the first
// unconfirmed ticket (every lower ticket is already confirmed). Anything else is not shown.
QStringList unissuedTickets(const QJsonObject& snapshot,const Integer& firstUnconfirmed){
 const auto raw=snapshot.value(QStringLiteral("next_unissued_tickets"));
 if(!raw.isArray()||raw.toArray().size()>100)return {};
 static const QRegularExpression canonical(QStringLiteral("^[1-9][0-9]{0,39}$"));
 QStringList result;std::optional<Integer> previous;
 for(const auto& value:raw.toArray()){
  const auto text=value.toString();
  if(!value.isString()||!canonical.match(text).hasMatch())return {};
  const Integer number{text.toStdString()};
  if(number<firstUnconfirmed||(previous&&number<=*previous))return {};
  previous=number;result.append(text);
 }
 return result;
}
QString grouped(const QString& digits){
 QString result;
 for(int i=0;i<digits.size();++i){if(i&&(digits.size()-i)%3==0)result+=',';result+=digits.at(i);}
 return result;
}
}
// 383500000000000000 -> "3.835e17" (four significant digits, trailing zeros dropped).
static QString scientificSpan(const QString& digits){
 if(digits.size()<5)return digits;
 QString mantissa=digits.left(4);while(mantissa.size()>1&&mantissa.endsWith(QLatin1Char('0')))mantissa.chop(1);
 if(mantissa.size()>1)mantissa.insert(1,QLatin1Char('.'));
 return mantissa+QStringLiteral("e")+QString::number(digits.size()-1);
}
ScientificCoveragePresentation scientificCoveragePresentation(const QJsonObject& snapshot,const CoverageLayout& layout){
 const auto unavailable=ScientificCoveragePresentation{QStringLiteral("Scientific coverage unavailable"),
  QStringLiteral("No complete, verified coverage summary for this snapshot. No zero is inferred."),false};
 const auto value=snapshot.value(QStringLiteral("scientific_coverage")).toObject();
 static const QRegularExpression hash(QStringLiteral("^[0-9a-f]{64}$"));
 if(!hash.match(snapshot.value("genesis").toString()).hasMatch()||
    !hash.match(snapshot.value("bestblockhash").toString()).hasMatch()||
    value.value("genesis")!=snapshot.value("genesis")||
    value.value("bestblockhash")!=snapshot.value("bestblockhash")||
    !value.value("height").isDouble()||value.value("height")!=snapshot.value("height"))return unavailable;
 const auto origin=integer(value,"origin"),width=integer(value,"range_width"),
  end=integer(value,"contiguous_end"),index=integer(value,"first_missing_index"),
  missingEnd=integer(value,"first_missing_end");
 const auto count=value.value("validated_ranges").toInteger(-1);
 if(!origin||!width||!end||!index||!missingEnd||*width<=0||count<0||
    *end!=*origin+(*width)*(*index)||*missingEnd!=*end+*width||*index>count)return unavailable;
 const auto last=integer(value,"last_validated_end");
 if(count==0){if(*index!=0||value.contains("last_validated_end"))return unavailable;}
 else if(!last||*last<*end||*last<=*origin||(*last-*origin)%*width!=0||
         (*last-*origin)/ *width<count)return unavailable;
 const Integer firstHuman=*index+1;
 ScientificCoveragePresentation result;
 result.available=true;
 result.confirmedTickets=count;
 // "Consecutive from origin" was always the first unconfirmed ticket minus one (Robert, 8 December 2026):
 // its place now lists the next tickets nobody holds yet.
 result.nextUnissued=unissuedTickets(snapshot,firstHuman);
 const auto confirmed=QLocale(QLocale::English).toString(count),first=decimal(firstHuman);
 const auto& next=result.nextUnissued;
 QString listed,cell;
 if(!next.isEmpty()){
  const auto gap=Integer{next.first().toStdString()}-firstHuman;
  const auto withGap=QStringLiteral("%1 · gap %2").arg(next.first(),grouped(decimal(gap)));
  // As many as fit in the cell; the full list stays in the tooltip.
  int shown=next.size();
  const auto line=[&](int n){return next.mid(0,n).join(QStringLiteral(", "))+(n<next.size()?QStringLiteral("…"):QString{});};
  if(layout.cellWidth>0&&layout.textWidth)
   while(shown>0&&layout.textWidth(line(shown))>layout.cellWidth)--shown;
  cell=shown>0?line(shown):withGap;
  listed=line(next.size());
  result.text=QStringLiteral("Confirmed tickets: %1 · First unconfirmed ticket: %2 · Next unissued: %3")
   .arg(confirmed,first,listed);
 }else{
  result.text=QStringLiteral("Confirmed tickets: %1 · First unconfirmed ticket: %2").arg(confirmed,first);
 }
 const auto label=[](const QString& title,const QString& value,const char* titleColor,const char* valueColor,const char* width){
  // One line per figure (Alex, 13 Dec 2026: the band was far too tall); the figure stays the brightest thing.
  return QStringLiteral("<td width='%1'><span style='font-size:12px;color:%2'>%3</span>&nbsp; "
                        "<span style='font-size:15px;font-weight:600;color:%4'>%5</span></td>")
   .arg(QLatin1String(width),QLatin1String(titleColor),title,QLatin1String(valueColor),value.toHtmlEscaped());
 };
 result.richText=QStringLiteral("<table width='100%' cellspacing='0' cellpadding='1'><tr>")
  +label(QStringLiteral("Confirmed tickets"),confirmed,"#a8c8cb","#d8f3ee",next.isEmpty()?"33%":"22%")
  +label(QStringLiteral("First unconfirmed ticket"),first,"#f3d49a","#f3d49a",next.isEmpty()?"34%":"22%")
  // Robert 20 Dec 2026: what the first unconfirmed ticket means for the coordinated search.
  +label(QStringLiteral("Search complete"),QStringLiteral("first %1").arg(scientificSpan(decimal(*end-*origin))),"#a8c8cb","#d8f3ee",next.isEmpty()?"33%":"22%")
  +(next.isEmpty()?QString{}:label(QStringLiteral("Next unissued tickets"),cell,"#a8c8cb","#d8f3ee","34%"))
  +QStringLiteral("</tr></table>");
 result.tooltip=QStringLiteral("Distinct ticket intervals confirmed in the chain.\nVerified snapshot %1 at height %2.\nConsecutive from origin: %6 tickets, [%3, %4).\nThe coordinated search is complete over its first %7 (every ticket before the first unconfirmed one).\nFirst unconfirmed interval: [%4, %5).\nTickets are assigned in random order.")
  .arg(value.value("bestblockhash").toString(),QString::number(value.value("height").toInteger()),
       decimal(*origin),decimal(*end),decimal(*missingEnd),decimal(*index)).arg(scientificSpan(decimal(*end-*origin)));
 if(!next.isEmpty())
  result.tooltip+=QStringLiteral("\nNext unissued tickets, held by nobody yet, lowest first: %1.\nGap from the first unconfirmed ticket to the next unissued one: %2.")
   .arg(listed,grouped(decimal(Integer{next.first().toStdString()}-firstHuman)));
 return result;
}
}
