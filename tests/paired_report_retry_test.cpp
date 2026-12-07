#include "app/paired_report_retry.h"
#include <iostream>
#include <stdexcept>
#include <string>

// The paired report fetch: one remote process per ticket at a time, growing
// waits after failures (1 s doubling to 60 s, shortened by at most a quarter),
// nothing more once the report is stored or the ticket is no longer current.
int main(){
 int checks=0;
 const auto check=[&](bool ok,const char* what){++checks;if(!ok)throw std::runtime_error(std::string("Paired report retry: ")+what);};
 using Retry=pgn::app::PairedReportRetry;
 try{
  Retry retry;
  qint64 draw=0;retry.random=[&](qint64 bound){check(bound>0,"empty random range");return qMin(draw,bound-1);};
  const QString ticket="ticket-a";
  qint64 now=1'000'000;

  check(retry.mayFetch(ticket,now),"a new ticket may be fetched");
  retry.started(ticket);
  check(!retry.mayFetch(ticket,now)&&!retry.mayFetch(ticket,now+600'000),"a second fetch started while one runs");

  // Failures: the wait doubles from 1 s and stays at one minute.
  qint64 expected=Retry::FirstWaitMs;
  for(int failure=0;failure<10;++failure){
   retry.finished(ticket,false,true,now);
   check(retry.waitMs(ticket)==expected,"wait does not double from 1 s up to 60 s");
   check(!retry.mayFetch(ticket,now+expected-1),"fetched again before the wait elapsed");
   check(retry.mayFetch(ticket,now+expected),"not fetched once the wait elapsed");
   retry.started(ticket);
   expected=qMin(expected*2,Retry::LongestWaitMs);
  }
  check(retry.waitMs(ticket)==Retry::LongestWaitMs,"the wait is not capped at one minute");

  // Jitter shortens a wait by at most a quarter, never lengthens it.
  draw=1'000'000;
  retry.finished(ticket,false,true,now);
  const auto shortest=Retry::LongestWaitMs-Retry::LongestWaitMs/4;
  check(!retry.mayFetch(ticket,now+shortest-1)&&retry.mayFetch(ticket,now+shortest),"jitter outside a quarter of the wait");

  // A stored report ends the retries.
  retry.started(ticket);
  retry.finished(ticket,true,true,now);
  check(!retry.tracking(ticket)&&retry.mayFetch(ticket,now),"a stored report kept its ticket waiting");

  // A ticket that is no longer current is forgotten after its failed fetch.
  const QString old="ticket-b";
  check(retry.mayFetch(old,now),"second ticket refused");
  retry.started(old);
  retry.finished(old,false,false,now);
  check(!retry.tracking(old),"a ticket that is no longer current is still retried");

  // Tickets are independent.
  draw=0;
  retry.started("ticket-c");retry.finished("ticket-c",false,true,now);
  check(!retry.mayFetch("ticket-c",now)&&retry.mayFetch("ticket-d",now),"one ticket's wait delayed another");
 }catch(const std::exception& error){std::cerr<<"FAIL "<<error.what()<<"\n";return 1;}
 std::cout<<"PASS "<<checks<<" paired report retry checks\n";
 return 0;
}
