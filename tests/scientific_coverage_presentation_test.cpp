#include "scientific_coverage_presentation.h"
#include <QCoreApplication>
#include <QJsonArray>
#include <boost/multiprecision/cpp_int.hpp>
#include <iostream>
#include <stdexcept>
int main(int argc,char**argv){
 QCoreApplication app(argc,argv);int checks=0;
 const auto need=[&](bool ok){++checks;if(!ok)throw std::runtime_error("Coverage presentation invariant failed");};
 using Integer=boost::multiprecision::cpp_int;
 const Integer origin{"150000000000000000000"},width{"200000000000000"};
 const auto dec=[](const Integer& x){return QString::fromStdString(x.str());};
 QJsonObject frame{{"genesis",QString(64,'1')},{"bestblockhash",QString(64,'a')},{"height",200}};
 QJsonObject coverage{{"genesis",frame.value("genesis")},{"bestblockhash",frame.value("bestblockhash")},{"height",200},
  {"origin",dec(origin)},{"range_width",dec(width)},{"contiguous_end",dec(origin+width*2)},
  {"first_missing_index","2"},{"first_missing_end",dec(origin+width*3)},
  {"validated_ranges",11324},{"last_validated_end",dec(origin+width*11325)}};
 frame.insert("scientific_coverage",coverage);
 auto shown=pgn::ui::scientificCoveragePresentation(frame);
 need(shown.available);need(shown.text.contains("Confirmed tickets: 11324")&&shown.firstMissing=="3");
 // Robert, 8 December 2026: "Consecutive from origin" only repeated the first unconfirmed ticket minus one.
 need(!shown.text.contains("Consecutive"));
 need(shown.text.contains("First unconfirmed ticket: 3"));need(shown.tooltip.isEmpty());
 need(shown.nextUnissued.isEmpty()&&!shown.text.contains("Next unissued"));
 {
  // The issuer's next unissued tickets: in the text.
  auto issued=frame;issued.insert("next_unissued_tickets",QJsonArray{"5","8","12","1240"});
  const auto all=pgn::ui::scientificCoveragePresentation(issued);
  need(all.nextUnissued==QStringList({"5","8","12","1240"}));
  need(all.text.contains("Next unissued: 5, 8, 12, 1240"));
  for(const auto& wrong:{QJsonArray{"2","5"},QJsonArray{"8","5"},QJsonArray{"5","5"},QJsonArray{"05"},QJsonArray{5},QJsonArray{"x"}}){
   auto bad=frame;bad.insert("next_unissued_tickets",wrong);
   const auto refused=pgn::ui::scientificCoveragePresentation(bad);
   need(refused.available&&refused.nextUnissued.isEmpty()&&!refused.text.contains("Next unissued"));
  }
 }
 {
  // The two counters of the band (Alex, 20 Dec 2026), on the figures of the live chain: tickets 1 to 1649 of 2.5e14.
  const Integer w{"250000000000000"};
  const auto at=[&](const Integer& index){auto live=frame;auto c=coverage;c.insert("range_width",dec(w));c.insert("contiguous_end",dec(origin+w*index));
   c.insert("first_missing_index",dec(index));c.insert("first_missing_end",dec(origin+w*(index+1)));c.insert("validated_ranges",index.convert_to<qint64>()+185);
   c.insert("last_validated_end",dec(origin+w*(index+400)));live.insert("scientific_coverage",c);return pgn::ui::scientificCoveragePresentation(live);};
  const auto now=at(1649);
  need(now.available&&now.confirmedTickets==1834&&now.firstMissing=="1650");
  need(now.firstBits==68&&now.lastBits==95&&now.bits==68&&now.domainPercent=="0.28%"&&now.skipped>.0164&&now.skipped<.0165);
  need(now.searchedFrom=="1.5e20"&&now.searchedTo=="1.5041e20");
  need(now.searched=="4.122e17"&&now.rangeFrom=="1.50e20"&&now.rangeTo=="1.51e20");
  // Alex, 25 Dec 2026: every confirmed ticket of the window counts, not only those in a row. The page does not know them.
  need(now.rangeTickets==-1&&now.rangePercent.isEmpty()&&now.rangeTotal==4000);
  need(now.rangeStart=="150000000000000000000"&&now.rangeEnd=="151000000000000000000");
  const auto counted=[&](const Integer& index,qint64 tickets){auto c=at(index);c.countRange(tickets);return c;};
  need(counted(1649,1700).rangeTickets==1700&&counted(1649,1700).rangePercent=="42%"&&counted(1649,1700).rangeDone==.425);
  // More than the whole chain has, or more than the window holds, is not a count.
  need(counted(1649,1835).rangeTickets==-1&&counted(3999,4001).rangeTickets==-1&&counted(1649,-1).rangeTickets==-1);
  // One ticket before the end is not 100%; one ticket done is more than nothing.
  need(counted(3999,3999).rangePercent=="99%"&&counted(1,1).rangePercent=="<1%"&&counted(1,40).rangePercent=="1%"&&counted(0,0).rangePercent=="0%");
  need(at(1).domainPercent=="<0.01%");
  const auto next=at(4000);need(next.rangeFrom=="1.51e20"&&next.rangeTo=="1.52e20"&&next.rangeStart=="151000000000000000000"&&next.rangeTickets==-1);
  // 2^68: the 68 box is full, the search stands in 69 bits. The numbers skipped before the origin never counted as done.
  const Integer last=((Integer{1}<<68)-origin)/w;
  need(at(last).bits==68&&at(last).domainDone>.999&&at(last).domainPercent=="99.9%");
  const auto after=at(last+1);need(after.bits==69&&after.domainDone<.001&&after.firstBits==68);
 }
 auto absent=frame;absent.remove("scientific_coverage");need(!pgn::ui::scientificCoveragePresentation(absent).available);
 auto stale=coverage;stale.insert("bestblockhash",QString(64,'b'));frame.insert("scientific_coverage",stale);
 need(!pgn::ui::scientificCoveragePresentation(frame).available);
 auto bad=coverage;bad.insert("contiguous_end",dec(origin+width));frame.insert("scientific_coverage",bad);
 need(!pgn::ui::scientificCoveragePresentation(frame).available);
 bad=coverage;bad.insert("first_missing_index",2);frame.insert("scientific_coverage",bad);
 need(!pgn::ui::scientificCoveragePresentation(frame).available);
 auto zero=coverage;zero.insert("contiguous_end",dec(origin));zero.insert("first_missing_index","0");
 zero.insert("first_missing_end",dec(origin+width));zero.insert("validated_ranges",0);zero.remove("last_validated_end");
 frame.insert("scientific_coverage",zero);shown=pgn::ui::scientificCoveragePresentation(frame);
 need(shown.available&&shown.confirmedTickets==0&&shown.text.contains("Confirmed tickets: 0")&&shown.text.contains("First unconfirmed ticket: 1"));
 std::cout<<"{\"PASS\":true,\"checks\":"<<checks<<",\"no_fake_zero\":true,\"branch_identity_checked\":true}\n";
}
