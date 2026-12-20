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
 need(shown.available);need(shown.text.contains("11,324"));
 // Robert, 8 December 2026: "Consecutive from origin" only repeated the first unconfirmed ticket minus one.
 need(!shown.text.contains("Consecutive")&&!shown.richText.contains("Consecutive"));
 need(shown.tooltip.contains("Consecutive from origin: 2 tickets"));
 need(shown.text.contains("First unconfirmed ticket: 3"));need(shown.richText.contains("Search complete")&&shown.richText.contains("first 4e14")&&shown.tooltip.contains("complete over its first 4e14"));need(shown.tooltip.contains(dec(origin+width*2)));
 need(shown.nextUnissued.isEmpty()&&!shown.text.contains("Next unissued"));
 {
  // The issuer's next unissued tickets replace the redundant cell, as many as fit.
  auto issued=frame;issued.insert("next_unissued_tickets",QJsonArray{"5","8","12","1240"});
  const auto all=pgn::ui::scientificCoveragePresentation(issued);
  need(all.nextUnissued==QStringList({"5","8","12","1240"}));
  need(all.text.contains("Next unissued: 5, 8, 12, 1240"));need(all.richText.contains("Next unissued tickets"));
  need(all.richText.contains("5, 8, 12, 1240<"));need(all.tooltip.contains("Gap from the first unconfirmed ticket to the next unissued one: 2."));
  const auto chars=[](const QString& text){return int(text.size());};
  const auto some=pgn::ui::scientificCoveragePresentation(issued,{8,chars});
  need(some.richText.contains("5, 8…<"));need(some.text.contains("Next unissued: 5, 8, 12, 1240"));
  need(pgn::ui::scientificCoveragePresentation(issued,{2,chars}).richText.contains(">5…<"));
  const auto none=pgn::ui::scientificCoveragePresentation(issued,{1,chars});
  need(none.richText.contains("5 · gap 2<"));
  auto far=frame;far.insert("next_unissued_tickets",QJsonArray{"12345"});
  need(pgn::ui::scientificCoveragePresentation(far,{1,chars}).richText.contains("12345 · gap 12,342<"));
  for(const auto& wrong:{QJsonArray{"2","5"},QJsonArray{"8","5"},QJsonArray{"5","5"},QJsonArray{"05"},QJsonArray{5},QJsonArray{"x"}}){
   auto bad=frame;bad.insert("next_unissued_tickets",wrong);
   const auto refused=pgn::ui::scientificCoveragePresentation(bad);
   need(refused.available&&refused.nextUnissued.isEmpty()&&!refused.richText.contains("Next unissued"));
  }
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
