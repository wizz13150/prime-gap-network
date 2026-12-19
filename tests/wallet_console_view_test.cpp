#include "ui/wallet_console_view.h"
#include "qt_offscreen_fixture.h"
#include <QApplication>
#include <QJsonArray>
#include <QMouseEvent>
#include <QKeyEvent>
#include <iostream>
#include <stdexcept>
static void require(bool okay,const char* message){if(!okay)throw std::runtime_error(message);}
static QStringList outputLines(QTreeWidget* output){QStringList lines;for(QTreeWidgetItemIterator it(output);*it;++it)lines<<(*it)->text(0);return lines;}
static int entries(QTreeWidget* output){int n=0;for(int i=0;i<output->topLevelItemCount();++i)n+=output->topLevelItem(i)->data(0,pgn::ui::ConsoleKindRole).toInt()==int(pgn::ui::ConsoleLine::Entry);return n;}
static void key(QWidget* widget,int code,Qt::KeyboardModifiers modifiers=Qt::NoModifier){QKeyEvent press(QEvent::KeyPress,code,modifiers);QApplication::sendEvent(widget,&press);}
int main(int argc,char** argv)try{
 if(!pgn::test::prepareOffscreen())return 2;QApplication app(argc,argv);
 using namespace pgn::wallet;using namespace pgn::ui;
 // Guards of the RPC layer, unchanged.
 const QByteArray exact="[9007199254740993,1530002999806485841567,0.0000000001,\"comma,colon:brace}quote\\\"\"]";
 require(validateConsoleCommand("getblock",exact).isEmpty(),"Exact valid parameters rejected");
 for(const auto* refused:{"stop","sendtoaddress","walletpassphrase","invalidateblock","pgnworksend","dumpprivkey","echojson"})require(!validateConsoleCommand(refused,"[]").isEmpty(),"A command that does not only read was accepted");
 require(!validateConsoleCommand("listdescriptors","[true]").isEmpty()&&validateConsoleCommand("listdescriptors","[false]").isEmpty()&&!validateConsoleCommand("gethdkeys","[{\"private\":true}]").isEmpty()&&validateConsoleCommand("gethdkeys","[]").isEmpty(),"Private keys reachable");
 for(const auto& bad:{QByteArray("{}"),QByteArray("["),QByteArray("[] {}"),QByteArray(65537,' ')})require(!validateConsoleCommand("getblock",bad).isEmpty(),"Malformed or oversized parameters accepted");
 require(!validateConsoleCommand("getinfo; stop", "[]").isEmpty(),"Command-language injection admitted");
 const auto wire=consoleRpcEnvelope("unique","getblock",exact);
 require(wire.contains(exact)&&wire.contains("9007199254740993")&&wire.contains("1530002999806485841567"),"Wire rounded exact integers");
 const auto formatted=formatConsoleJson(wire);
 require(formatted.contains("1530002999806485841567")&&QJsonDocument::fromJson(formatted.toUtf8())==QJsonDocument::fromJson(wire),"Presentation changed JSON semantics or exact numbers");

 // The command line: each argument exactly as typed, words as text, numbers and JSON as JSON.
 const auto typed=parseConsoleCommandLine("  getblock 9007199254740993 1530002999806485841567 0.0000000001 \"comma,colon:brace}quote\\\"\"  ");
 require(typed.error.isEmpty()&&typed.method=="getblock"&&typed.parameters==exact&&typed.arguments.size()==4,"Command line changed exact arguments");
 require(parseConsoleCommandLine("getpgnworkview tickets 0 5").parameters=="[\"tickets\",0,5]","Words or numbers sent with the wrong type");
 require(parseConsoleCommandLine("getblockhash 00000a 007").parameters=="[\"00000a\",\"007\"]","Hash-like words became numbers");
 require(parseConsoleCommandLine("x 'it is' \"42\" true null [1,{\"a\":\"] }\"}] {\"b\":[2]}").parameters=="[\"it is\",\"42\",true,null,[1,{\"a\":\"] }\"}],{\"b\":[2]}]","Quoted text or JSON arguments changed");
 require(parseConsoleCommandLine("help").parameters=="[]"&&parseConsoleCommandLine("").method.isEmpty(),"Empty arguments not an empty array");
 for(const auto* bad:{"x \"open","x [1,2","x {\"a\":1","x 'open","x [1]]","x \"a\"b"})require(!parseConsoleCommandLine(bad).error.isEmpty(),"Broken argument accepted");
 require(consoleHistoryLine("walletpassphrase \"hunter2 secret\" 60")=="walletpassphrase"&&consoleHistoryLine("getblock abc 2")=="getblock abc 2","History kept a secret or lost a plain command");
 require(!consoleCommandChange("stop").isEmpty()&&!consoleCommandChange("sendtoaddress").isEmpty()&&consoleCommandChange("getpgnworkview").isEmpty(),"Changing commands not told apart from reads");
 require(consoleSuggestion("getpgnworkviews",bundledCoreConsoleCommands())=="getpgnworkview","No suggestion for a near miss");
 for(const auto& name:pgnConsoleCommands())require(bundledCoreConsoleCommands().contains(name)&&consoleCommandHelp(name),"A PGN command lacks completion or help");
 require(pgnConsoleCommands().contains("getpgnworkview")&&pgnConsoleCommands().size()>=12,"PGN command reminder incomplete");
 // The reply reader keeps exact numbers and spans; a large first member never hides the next ones.
 {ConsoleJsonNode root;ConsoleJsonReader reader("{\"a\":[1530002999806485841567,\"x\\n\\u00e9\"],\"b\":{}}");require(reader.read(root)&&root.children.size()==2&&root.children[0].children[0].text=="1530002999806485841567"&&root.children[0].children[1].text==QString("x\né"),"Reply reader changed values");
  QByteArray big="{\"rows\":[";for(int i=0;i<9000;++i)big+=(i?",":"")+QByteArray::number(i);big+="],\"total\":9000}";
  ConsoleJsonNode bounded;ConsoleJsonReader limited(big,100);require(limited.read(bounded)&&bounded.children.size()==2&&bounded.children[1].key=="total"&&bounded.children[0].count==9000&&bounded.children[0].children.size()<=100,"Bounded reader lost a member or kept too much");
  require(consoleReplyResult("{\"result\":[1530002999806485841567],\"error\":null,\"id\":\"u\"}")==QByteArray("[1530002999806485841567]"),"Result bytes not exact");}
 // Errors in plain words.
 require(explainConsoleFailure("getpgnworkviews","Core RPC error (-32601): Method not found",bundledCoreConsoleCommands()).detail.contains("getpgnworkview"),"Unknown command without a suggestion");
 require(explainConsoleFailure("getblock","Core RPC error (-1): getblock \"blockhash\" ( verbosity )",{}).title.contains("Wrong arguments"),"Usage error not explained");
 require(explainConsoleFailure("getbalances","Core RPC error (-19): Wallet file not specified",{}).detail.contains("Displayed wallet"),"Wallet scope not suggested");
 require(explainConsoleFailure("getblockchaininfo","Verified Core connection required",{}).title.contains("not ready"),"Connection error not explained");

 WalletConsoleView::Reply reply;int calls=0;QString receivedMethod;QByteArray receivedParams;bool receivedWallet=false;
 auto* view=new WalletConsoleView([&](QString method,QByteArray params,bool wallet,auto done){++calls;receivedMethod=method;receivedParams=params;receivedWallet=wallet;reply=std::move(done);});
 auto* method=view->findChild<QLineEdit*>("pgn-console-method");auto* scope=view->findChild<QComboBox*>("pgn-console-scope");auto* output=view->findChild<QTreeWidget*>("pgn-console-output");
 auto* status=view->findChild<QLabel*>("pgn-console-status");auto* hint=view->findChild<QLabel*>("pgn-console-hint");auto* execute=view->findChild<QPushButton*>("pgn-console-execute");
 auto* clear=view->findChild<QPushButton*>("pgn-console-clear");auto* copy=view->findChild<QPushButton*>("pgn-console-copy");auto* pgnList=view->findChild<QListWidget*>("pgn-console-pgn-commands");
 require(method&&scope&&output&&status&&hint&&execute&&clear&&copy&&pgnList,"Console controls missing");
 require(calls==0,"Opening console executed a command");view->execute();require(calls==0,"Empty method executed");
 require(entries(output)==0&&outputLines(output).join(' ').contains("Never run a command someone sent you"),"Missing safety reminder");
 auto* complete=method->completer();
 // Only the commands the console runs are offered (Fable audit of lots 141-142: it only reads).
 require(complete&&complete->model()->rowCount()>=40,"Missing command-name catalogue");
 {QStringList offered;for(int i=0;i<complete->model()->rowCount();++i)offered<<complete->model()->index(i,0).data().toString();
  require(offered.contains("getpgnworkview")&&offered.contains("getblockchaininfo"),"Read commands missing from the catalogue");
  for(const auto& name:offered)require(pgn::wallet::consoleCommandReads(name),"A command that changes something is offered");
  require(!offered.contains("sendtoaddress")&&!offered.contains("dumpprivkey")&&!offered.contains("stop"),"A writing command is offered");}
 view->resize(1200,640);view->show();method->setFocus();app.processEvents();
 auto openCompletion=[&](const QString& prefix,const QString& choice){
  method->setText(prefix);complete->setCompletionPrefix(prefix);complete->complete();app.processEvents();
  const auto matches=complete->completionModel()->match(complete->completionModel()->index(0,0),Qt::EditRole,choice,1,Qt::MatchExactly);
  require(matches.size()==1,"Requested command missing from prefix completions");
  complete->popup()->setCurrentIndex(matches.first());
  require(complete->popup()->isVisible(),"Completion popup did not open");
  return matches.first();
 };
 const auto pgnRow=openCompletion("getpgnw","getpgnworkview");
 require(pgnRow.data(ConsoleSummaryRole).toString().contains("Tickets"),"Completion without its summary");
 key(method,Qt::Key_Tab);app.processEvents();
 require(method->text()=="getpgnworkview "&&calls==0,"Completion of a command with arguments");
 require(hint->text().contains("kind")&&hint->text().contains("tickets, audits or ticket_series"),"Inline help does not show the argument under the cursor");
 method->setText("getpgnworkview tickets 0");method->setCursorPosition(method->text().size());app.processEvents();require(hint->text().contains("First row"),"Inline help did not follow the cursor");
 openCompletion("getblo","getblockchaininfo");
 key(method,Qt::Key_Tab);app.processEvents();
 require(method->text()=="getblockchaininfo"&&calls==0&&entries(output)==0,"Tab completion executed or altered output");
 openCompletion("getblockc","getblockcount");
 key(method,Qt::Key_Return);app.processEvents();
 require(method->text()=="getblockcount"&&calls==0&&!complete->popup()->isVisible(),"Enter executed the selected command");
 complete->setCompletionPrefix("sto");require(complete->currentCompletion()!="stop","stop offered by a console that only reads");
 const auto selected=openCompletion("getwal","getwalletinfo");
 const auto local=complete->popup()->visualRect(selected).center();
 const auto global=complete->popup()->viewport()->mapToGlobal(local);
 QMouseEvent press(QEvent::MouseButtonPress,QPointF(local),QPointF(global),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
 QMouseEvent release(QEvent::MouseButtonRelease,QPointF(local),QPointF(global),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
 QApplication::sendEvent(complete->popup()->viewport(),&press);QApplication::sendEvent(complete->popup()->viewport(),&release);app.processEvents();
 require(method->text()=="getwalletinfo"&&calls==0,"Mouse completion executed a command or failed to insert it");
 method->setText("not_a_known_rpc");require(calls==0&&hint->text().contains("No command is called"),"Unknown manual method triggered an implicit RPC or no warning");
 method->setText("getpgnworkviews");app.processEvents();require(hint->text().contains("Did you mean")&&hint->text().contains("getpgnworkview"),"No inline suggestion");

 // A broken argument sends nothing and says why.
 method->setText("getpgnworkview \"tickets 0");view->execute();require(calls==0&&status->text().contains("closing quote"),"Broken argument sent or not explained");

 // Exact execution, scope, one request at a time; the arguments never reach the output.
 method->setText("getblock 9007199254740993 1530002999806485841567 0.0000000001 \"comma,colon:brace}quote\\\"\"");scope->setCurrentIndex(1);view->execute();view->execute();
 require(calls==1&&receivedMethod=="getblock"&&receivedParams==exact&&receivedWallet&&!execute->isEnabled(),"Duplicate request, wrong scope or rounded parameters");
 reply("{\"result\":[1530002999806485841567,{\"deep\":{\"text\":\"a,b\"}}],\"id\":\"unique\"}",{});
 auto lines=outputLines(output).join('\n');
 require(execute->isEnabled()&&lines.contains("[0]: 1530002999806485841567")&&lines.contains("text: \"a,b\"")&&!lines.contains("comma,colon"),"Response rounded or input parameters leaked to the output");
 require(output->topLevelItem(output->topLevelItemCount()-1)->isExpanded(),"Small answer not unfolded");
 // Copies are exact: the result, and one value.
 require(copy->isEnabled(),"Copy unavailable after a result");copy->click();
 require(view->property("pgn_console_copied").toString().contains("1530002999806485841567")&&QJsonDocument::fromJson(view->property("pgn_console_copied").toString().toUtf8()).isArray(),"Result copy not exact JSON");
 QTreeWidgetItem* number=nullptr;for(QTreeWidgetItemIterator it(output);*it;++it)if((*it)->text(0)=="[0]: 1530002999806485841567")number=*it;
 require(number,"Number line missing");output->setCurrentItem(number);output->setFocus();key(output,Qt::Key_C,Qt::ControlModifier);app.processEvents();
 require(view->property("pgn_console_copied").toString()=="1530002999806485841567","Value copy not exact");
 // A failure says what happened and what to do; controls come back.
 scope->setCurrentIndex(0);method->setText("getpgnworkview tickets");view->execute();reply({},"Core RPC error (-32601): Method not found");
 lines=outputLines(output).join('\n');
 require(status->text().contains("Command failed")&&execute->isEnabled()&&lines.contains("Unknown command"),"Failure hid outcome, explanation or latched controls");
 view->execute();reply({},"Core connection changed; check command outcome");require(status->text().contains("Command failed")&&execute->isEnabled(),"Transport failure hid outcome");
 // A name this console does not run is refused before anything is sent (Fable audit of lots 141-142).
 {const int before=calls;method->setText("getpgnworkviews tickets");view->execute();require(calls==before&&status->text().contains("only reads"),"Unknown command sent to the node");}

 // The console only reads: a command that changes the node or the wallet, or shows a private key, never leaves,
 // even confirmed; its secret argument stays out of the output and of the history.
 const int beforeSecret=calls;method->setText("walletpassphrase \"hunter2 secret\" 60");scope->setCurrentIndex(1);view->execute();view->execute();
 require(calls==beforeSecret&&execute->text()=="Execute"&&status->text().contains("only reads"),"walletpassphrase sent by a console that only reads");
 require(!outputLines(output).join('\n').contains("hunter2"),"Secret argument in the output");
 for(const auto* refused:{"stop","sendtoaddress pgn1abc 1","invalidateblock 00","pgnworksend x","setmocktime 1","listdescriptors true","gethdkeys {\"private\":true}","verifychain"}){
  method->setText(refused);view->execute();view->execute();require(calls==beforeSecret,QString("Console sent %1").arg(refused).toUtf8().constData());}
 method->setText("listdescriptors");view->execute();require(calls==beforeSecret+1&&receivedMethod=="listdescriptors"&&receivedParams=="[]","Public descriptors refused");reply("{\"result\":[],\"id\":\"u\"}",{});
 // History on the arrow keys: refused commands are not kept.
 method->clear();method->setFocus();
 key(method,Qt::Key_Up);require(method->text()=="listdescriptors","History kept a refused command");
 key(method,Qt::Key_Up);require(method->text()=="getpgnworkview tickets","History order");
 key(method,Qt::Key_Down);key(method,Qt::Key_Down);require(method->text().isEmpty(),"History did not return to the draft");

 // One click on a quick command runs a read on the right scope; a PGN command is written, not run.
 auto* balances=view->findChild<QPushButton*>("pgn-console-quick-5");require(balances&&balances->text()=="Balances","Quick commands missing");
 scope->setCurrentIndex(0);balances->click();require(receivedMethod=="getbalances"&&receivedWallet&&receivedParams=="[]","Quick command wrong method or scope");reply("{\"result\":{\"mine\":{\"trusted\":1.5}},\"id\":\"u\"}",{});
 const int beforePanel=calls;emit pgnList->itemClicked(pgnList->item(0));
 require(calls==beforePanel&&method->text()==pgnList->item(0)->text()+" ","PGN reminder ran a command or did not write it");

 // F1 asks the node for the command's help; full help refreshes the completion catalogue.
 method->setText("getblock abc");method->setFocus();key(method,Qt::Key_F1);require(receivedMethod=="help"&&receivedParams=="[\"getblock\"]","F1 did not ask for the command's help");
 reply("{\"result\":\"getblock \\\"blockhash\\\" ( verbosity )\\n\\nIf verbosity is 0...\",\"id\":\"u\"}",{});
 require(outputLines(output).join('\n').contains("getblock \"blockhash\" ( verbosity )"),"Help text not shown line by line");
 method->setText("help");view->execute();
 reply("{\"result\":\"== Test ==\\nhelp\\ngetblockcount\\nstop\\n\"}",{});
 complete->setCompletionPrefix("getblockc");require(complete->currentCompletion()=="getblockcount","Explicit help did not refresh the in-memory command catalogue");
 complete->setCompletionPrefix("sto");require(complete->currentCompletion()!="stop","Help offered a command the console refuses");

 // Bounded output: large answers are cut for display, old ones leave, the newest stays.
 for(int i=0;i<5;++i){method->setText("getrawmempool");view->execute();QByteArray rows="{\"result\":[";for(int r=0;r<20000;++r)rows+=(r?",":"")+QByteArray::number(r);rows+="],\"id\":\"u\"}";reply(rows,{});}
 require(view->property("pgn_console_held_lines").toInt()<=WalletConsoleView::HeldLinesLimit&&output->topLevelItem(output->topLevelItemCount()-1)->text(0).startsWith("getrawmempool"),"Unbounded console output");
 require(outputLines(output).join('\n').contains("more not shown here"),"Cut answer not said");
 for(int i=0;i<3;++i){method->setText("getmempoolinfo");view->execute();reply("{\"result\":\""+QByteArray(900000,'x')+"\"}",{});}
 require(view->property("pgn_console_held_bytes").toLongLong()<=WalletConsoleView::HeldBytesLimit,"Unbounded held replies");
 clear->click();require(entries(output)==0&&method->text().isEmpty(),"Clear retained visible input/output");
 method->setText("getblockchaininfo");view->execute();delete view;reply("{\"result\":null}",{});
 std::cout<<"PASS explicit execution, exact JSON in and out, inline help, history without secrets, confirmation of changes, quick reads, clear errors, bounded output and late lifetime\n";
 return 0;
}catch(const std::exception& error){std::cerr<<"FAIL "<<error.what()<<'\n';return 1;}
