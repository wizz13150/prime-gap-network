#pragma once
#include <QHash>
#include <QJsonObject>
#include <QRegularExpression>
#include <QString>

namespace pgn::ui {

// The right end of the ticket rail is the one place that names the current
// mining problem: one short line, a precise name, never "needs attention".

inline QString miningGatewayProblem(int status,bool ticket)
{
 const char* name="request refused";
 switch(status){
 case 401:case 403:name="access refused";break;
 case 404:name="unknown address";break;
 case 408:case 504:name="answer too slow";break;
 case 409:name="new block";break;
 case 429:name="too many requests";break;
 case 500:name="internal error";break;
 case 502:name="its node is down";break;
 case 503:name=ticket?"no ticket available":"not ready";break;
 default:if(status>=500)name="server error";
 }
 return QString("Gateway %1: %2").arg(status).arg(name);
}

inline QString miningProblemRead(const QString& reason,bool offline)
{
 auto text=reason.simplified();
 // The countdown of an automatic restart follows the name of the problem.
 QString retry;
 static const QRegularExpression countdown(" · retrying in \\d+ s( \\(\\d+\\))?$");
 if(const auto match=countdown.match(text);match.hasMatch()){
  retry=match.captured();
  text.chop(retry.size());
 }
 text.remove(QRegularExpression("^(((Light Miner|Mining) needs attention|Mining controller|Mining)( ·|:|$) ?)+"));
 text.remove(QRegularExpression(" · retrying automatically$"));
 text.remove(QRegularExpression("^Waiting for Gold Work · (?!.*HTTP )"));
 text=text.trimmed();
 static const QRegularExpression http("\\b(?:HTTP|Gateway) (\\d{3})\\b");
 if(const auto match=http.match(text);match.hasMatch()){
  const bool ticket=!text.contains("Waiting for Gold Work")&&!text.contains("not ready");
  return miningGatewayProblem(match.captured(1).toInt(),ticket)+retry;
 }
 struct Rule{const char* pattern;const char* name;};
 static const Rule rules[]={
  {"WorkClockDiffers|Local clock precedes","Check this computer's clock · time differs from the node"},
  {"Work-service connection ended during the response","Incomplete reply · retrying"},
  {"(cuda|gpu|device|vram).*out of memory|out of memory.*(cuda|gpu|device|vram)|CUDA_ERROR_OUT_OF_MEMORY","GPU out of memory"},
  {"out of memory|memoryerror|not enough memory|paging file|cannot allocate memory|winerror (8|14|1455)\\b|errno 12\\b|0xC0000017|0xC000012D","Out of memory"},
  {"disk full|no space left|not enough space|winerror 112\\b|errno 28\\b","Disk full"},
  {"WAL budget|results storage","Local results storage is full"},
  {"Active parent changed|^Network changed","Network changed during the audit"},
  {"assignment changed","Audit assignment changed"},
  {"Invalid audit actor signature|audit rejected","Audit rejected: wrong signature"},
  {"relay is not ready|synchronizing|gateway is syncing","Gateway is syncing"},
  {"relay head changed|WorkHeadChanged|WorkPlanChanged|^New block","New block · updating work"},
  {"public-key pin differs|gateway identity","Gateway identity changed"},
  {"Work clock|gateway clock","Gateway clock is wrong"},
  {"malformed work-service|unexpected work-service|exceeded its limit|unexpected .*Gold|^Gateway sent","Gateway sent a bad answer"},
  {"Work issuer is unavailable|^Ticket issuer not","Ticket issuer not reachable"},
  {"independent Work issuer|^No ticket issuer","No ticket issuer reachable"},
  {"retired an unissued|^Ticket issuer changed","Ticket issuer changed"},
  {"lease expired|^Ticket expired","Ticket expired · asking for a new one"},
  {"^No network$","No network"},
  // The proof was not built here: the gateway has nothing to do with it, and the miner tries again by itself.
  {"^Gold report retained\\. (?!Waiting to retry)|^Report kept · proof","Report kept · proof not ready, retrying"},
  {"^Gold (catalogue|candidate|claim) retained|^Gold kept","Gold kept · proof not ready, retrying"},
  {"report retained|^Report kept","Report kept · gateway not answering"},
  {"audit answer retained|audit receipt waiting|^Audit kept","Audit kept · gateway not answering"},
  {"audit confirmation differs","Gateway confirmed another audit"},
  {"audit offer waiting|^Audit request waiting","Audit request waiting for the gateway"},
  {"report could not be delivered|^Report not delivered","Report not delivered · next ticket"},
  {"Gold audit needs attention|^Audit could not","Audit could not be prepared"},
  {"audit calculation could not|^Audit result","Audit result could not be saved"},
  {"report opening needs|^Report details","Report details could not be sent"},
  {"Gold proof|proof builder","Gold proof could not be built"},
  {"Gold follow-up","Gold follow-up could not be sent"},
  {"could not record the stop|^Stop request","Stop request could not be saved"},
  {"gateway is not configured|no gateway configured","No gateway configured"},
  {"protected wallet|wallet setup|receiving address|^No wallet","No wallet: open the Wallet tab"},
  {"no assignment for this wallet|WorkNotAssigned|^No ticket for","No ticket for this wallet yet"},
  {"rounds are finished|next Gold plan|^All tickets done","All tickets done · waiting for a block"},
  {"WorkPlanInactive|ticket plan","No ticket plan at this block"},
  {"previous Gold session|^Previous miner","Previous miner is still closing"},
  {"SessionControllerBusy|another miner","Another miner is already running"},
  {"WorkConfirmedReportMismatch|confirmed another report","Gateway confirmed another report"},
  {"WorkReceiptRejected|refused the audit receipt","Gateway refused the audit receipt"},
  {"WorkAuditPoolUnavailable|refused the audit request","Gateway refused the audit request"},
  {"WorkRoundAlreadyAudited|already audited","Ticket already audited"},
  {"WorkConnectionError|refused a request|gateway refused the request","Gateway refused the request"},
  {"GPU gaps differ|outside the reference range|^This card gave","This card gave a wrong result · it cannot mine"},
  {"estimated ticket time|qualification exceeded|^This card is too slow","This card is too slow to finish a ticket in time"},
  {"Insufficient (free )?GPU memory|^Not enough free memory","Not enough free memory on this card"},
  {"OpenCL requires|no qualified|limits could not be measured|^This card cannot run","This card cannot run the mining program"},
  {"GPU qualification|Native GPU|^The check of this card","The check of this card could not finish"},
  {"NVIDIA driver utility not found|NVIDIA driver not found","NVIDIA driver not found"},
  {"NVIDIA hardware query failed|nvidia.*(fail|timed out|communicate|lost|not responding)|unknown error.*cuda|CUDA_ERROR","NVIDIA driver not responding"},
  {"(runtime discovery|GPU check|preparation).*timed out","Local GPU check timed out"},
  {"local runtime could not start|GPU check could not","Local GPU check could not start"},
  {"invalid response|exceeds 256 KiB|GPU check gave","Local GPU check gave a bad answer"},
  {"preparation was refused","Local GPU setup was refused"},
  {"(engine host|mining controller) is missing|GPU engine file","GPU engine file missing"},
  {"worker is missing|^Miner file","Miner file missing"},
  {"work profile is unavailable|no compatible","No compatible GPU"},
  {"configured GPU","Configured GPU not detected"},
  {"network identity","Network identity not verified"},
  {"^CalledProcessError$|^GPU engine crashed$","GPU engine crashed"},
  {"^TimeoutExpired$|^GPU engine not","GPU engine not responding"},
  {"^PermissionError$|errno 13\\b|^File access","File access refused"},
  {"^FileNotFoundError$|^A miner file","A miner file is missing"},
  {"^(sqlite3\\.)?(OperationalError|DatabaseError|IntegrityError)$|^Local database","Local database error"},
  {"^OSError|^File or disk","File or disk error"},
  {"^Reconnecting|^Miner link","Miner link lost · retrying"},
 };
 static const QRegularExpression unreachable("relay unavailable|WorkServiceUnavailable|Work-service connection failed|gateway not reachable",
                                             QRegularExpression::CaseInsensitiveOption);
 for(const auto& rule:rules)
  if(QRegularExpression(rule.pattern,QRegularExpression::CaseInsensitiveOption).match(text).hasMatch())return rule.name+retry;
 if(unreachable.match(text).hasMatch())return (offline?QString("No network"):QString("Gateway not reachable"))+retry;
 static const QRegularExpression identifier("^_?[A-Z][A-Za-z0-9_]*(Error|Exception|Expired|Interrupt)$");
 if(identifier.match(text).hasMatch())text="Miner error: "+text;
 if(text.startsWith("Waiting for a Gold ticket · "))text="No ticket: "+text.mid(28);
 text.replace("Light Miner","Miner");
 text.remove(QRegularExpression("\\s*needs attention\\.?",QRegularExpression::CaseInsensitiveOption));
 if(text.isEmpty()||text.compare("unavailable",Qt::CaseInsensitive)==0)text="Miner stopped without giving a reason";
 return (text.size()>72?text.left(71).trimmed()+QString("…"):text)+retry;
}

// The rail asks for the same words at each of its paintings, and finding them tries sixty patterns: the last ones are kept.
inline QString miningProblem(const QString& reason,bool offline=false)
{
 static thread_local QHash<QString,QString> known;
 const QString key=(offline?QLatin1Char('-'):QLatin1Char('+'))+reason;
 if(const auto found=known.constFind(key);found!=known.cend())return *found;
 if(known.size()>=64)known.clear();
 return *known.insert(key,miningProblemRead(reason,offline));
}

inline QString miningAttentionStatus(const QString& reason){return miningProblem(reason);}

// Some worker messages describe a wait or a failure; the others are ordinary progress.
inline bool miningMessageIsProblem(const QString& message)
{
 static const QRegularExpression problem("^Waiting for |waiting to retry|waiting for retry|waiting for the relay|"
                                         "needs attention|could not|(report|catalogue|candidate|claim) retained|retrying in \\d+ s",
                                         QRegularExpression::CaseInsensitiveOption);
 return problem.match(message).hasMatch();
}

struct MiningStatusLine {
 QString text;
 bool problem{false};
 bool stopped{false};
};

// No card that can mine here: this computer runs a Full Node but cannot mine. Said plainly instead of
// 'awaiting assignment', which read as a broken miner (Alex, 9 Dec 2026: the GPU mines on another PC).
inline bool miningNoLocalGpu(const MiningStatusLine& line)
{
 return line.text==QLatin1String("NVIDIA driver not found")||line.text==QLatin1String("No compatible GPU");
}

// The cards of a linked computer leave tab 01 with its link: say who is missing, not that nothing mines.
inline QString miningNoGpuTitle(const QStringList& silent)
{
 if(silent.isEmpty())return QStringLiteral("This computer does not mine · no compatible GPU");
 return QStringLiteral("No compatible GPU here · ")+silent.join(QStringLiteral(", "))+(silent.size()==1?QStringLiteral(" is"):QStringLiteral(" are"))+QStringLiteral(" not connected");
}

// An empty line means an ordinary state, which keeps its ordinary short caption.
inline MiningStatusLine miningStatusLine(const QJsonObject& frame,const QString& stage,const QString& startup)
{
 const auto phase=frame.value("phase").toString(),message=frame.value("message").toString();
 const bool offline=frame.value("computer_offline").toBool();
 for(const auto* normal:{"Searching","Auditing","Stopping","Synchronizing"})if(phase==QLatin1String(normal))return {};
 if(phase=="Disconnected")return {"Miner link lost · retrying",true,false};
 if(phase=="Needs attention")return {miningProblem(message,offline),true,true};
 if(phase=="Restarting"||phase=="Reconnecting"||miningMessageIsProblem(message))
  return {miningProblem(message,offline),true,false};
 if(stage.isEmpty()||stage=="ready"||stage=="monitor_only")return {};
 if(stage=="preparing")return {"Checking the GPU",false,false};
 return {miningProblem(startup,offline),true,false};
}

}
