#include "scientific_coverage_presentation.h"
#include "range_start_text.h"
#include <boost/multiprecision/cpp_int.hpp>
#include <QJsonArray>
#include <QJsonValue>
#include <QRegularExpression>
#include <algorithm>
#include <cmath>
#include <optional>

namespace pgn::ui {
namespace {
using Integer=boost::multiprecision::cpp_int;
// The project searches up to 95-bit numbers.
constexpr int DomainLastBits=95;
// One range of the band covers 1e18 numbers, 4000 tickets of 2.5e14: about eight days with two miners (Alex, 20 Dec 2026).
constexpr int RangeStepDigits=18;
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
static QString scientificSpan(const QString& digits,int kept=4){
 if(digits.size()<5)return digits;
 QString mantissa=digits.left(kept);while(mantissa.size()>1&&mantissa.endsWith(QLatin1Char('0')))mantissa.chop(1);
 if(mantissa.size()>1)mantissa.insert(1,QLatin1Char('.'));
 return mantissa+QStringLiteral("e")+QString::number(digits.size()-1);
}
// Parts of `whole`, rounded down: a counter never reads 100% before the last ticket.
static double share(const Integer& part,const Integer& whole){return whole<=0?0:double(Integer(part*1000000/whole))/1000000;}
// 151000000000000000000 -> "1.51e20", with every digit up to the step of the ranges.
static QString rangeBound(const Integer& value,int stepDigits){
 const auto digits=decimal(value);const int kept=int(digits.size())-stepDigits;
 if(kept<1)return digits;
 return digits.left(1)+(kept>1?QLatin1Char('.')+digits.mid(1,kept-1):QString{})+QLatin1Char('e')+QString::number(digits.size()-1);
}
static void fillDomain(ScientificCoveragePresentation& out,const Integer& origin,const Integer& width,const Integer& end){
 const auto bitsOf=[](const Integer& value){return value<=0?1:int(boost::multiprecision::msb(value))+1;};
 out.firstBits=bitsOf(origin);out.bits=bitsOf(end);out.lastBits=std::max(DomainLastBits,out.bits);
 const Integer zoneEnd=Integer{1}<<out.bits,zoneStart=std::max(origin,Integer(zoneEnd>>1));
 out.skipped=share(zoneStart-Integer(zoneEnd>>1),Integer(zoneEnd>>1));
 out.domainDone=share(end-zoneStart,zoneEnd-zoneStart);
 const double percent=out.domainDone<.1?std::floor(out.domainDone*10000)/100:std::floor(out.domainDone*1000)/10;
 out.domainPercent=QString::number(percent,'f',percent<10?2:1)+QLatin1Char('%');
 out.searchedFrom=ticketRangeStartText(decimal(origin));out.searchedTo=scientificSpan(decimal(end),5);out.searched=scientificSpan(decimal(end-origin));
 const Integer step=boost::multiprecision::pow(Integer{10},RangeStepDigits),from=end/step*step,to=from+step,begin=std::max(origin,from);
 out.rangeFrom=rangeBound(from,RangeStepDigits);out.rangeTo=rangeBound(to,RangeStepDigits);
 out.rangeDone=share(end-begin,to-begin);out.rangePercent=QString::number(int(out.rangeDone*100))+QLatin1Char('%');
 out.rangeTickets=Integer((end-begin)/width).convert_to<qint64>();out.rangeTotal=Integer((to-begin+width-1)/width).convert_to<qint64>();
}
ScientificCoveragePresentation scientificCoveragePresentation(const QJsonObject& snapshot){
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
 // Plain digits, like the ticket numbers everywhere else in the application (Alex, 20 Dec 2026).
 const auto confirmed=QString::number(count),first=decimal(firstHuman);
 result.firstMissing=first;
 fillDomain(result,*origin,*width,*end);
 const auto& next=result.nextUnissued;
 const QString listed=next.join(QStringLiteral(", "));
 result.text=QStringLiteral("Confirmed tickets: %1 \u00b7 First unconfirmed ticket: %2").arg(confirmed,first);
 if(!next.isEmpty())result.text+=QStringLiteral(" \u00b7 Next unissued: %1").arg(listed);
 result.tooltip=QStringLiteral("Distinct ticket intervals confirmed in the chain.\nVerified snapshot %1 at height %2.\nConsecutive from origin: %6 tickets, [%3, %4).\nThe coordinated search is complete over its first %7 (every ticket before the first unconfirmed one).\nFirst unconfirmed interval: [%4, %5).\nTickets are assigned in random order: some are confirmed beyond the first missing one.\nEach box is one bit length. The numbers before the origin %3 were not searched here and are never counted.")
  .arg(value.value("bestblockhash").toString(),QString::number(value.value("height").toInteger()),
       decimal(*origin),decimal(*end),decimal(*missingEnd),decimal(*index)).arg(scientificSpan(decimal(*end-*origin)));
 if(!next.isEmpty())
  result.tooltip+=QStringLiteral("\nNext unissued tickets, held by nobody yet, lowest first: %1.\nGap from the first unconfirmed ticket to the next unissued one: %2.")
   .arg(listed,grouped(decimal(Integer{next.first().toStdString()}-firstHuman)));
 return result;
}
}
