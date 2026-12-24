#include "ui/wallet_core_view.h"
#include <QApplication>
#include <QTemporaryDir>
#include <QTabWidget>
#include <QTableWidget>
#include <QStackedWidget>
#include <QTabBar>
#include <QFrame>
#include <QPushButton>
#include <QLineEdit>
#include <QLabel>
#include <QFontInfo>
#include <QTabBar>
#include <QDialog>
#include <QButtonGroup>
#include <QDir>
#include <QFileInfo>
#include <memory>
#include <iostream>
int main(int argc,char** argv){
 QApplication app(argc,argv);QTemporaryDir empty;
 std::unique_ptr<QWidget> view(pgn::ui::createWalletCoreView(empty.path()));view->resize(1380,800);view->show();app.processEvents();
 auto* outer=view->findChild<QTabWidget*>("pgn-wallet-subtabs");auto* account=view->findChild<QWidget*>("pgn-wallet-account");
 if(!outer||outer->count()!=3||!account||account->isEnabled()||view->property("pgn_wallet_frontend_loaded").toBool())return 1;
 auto* pages=account->findChild<QTabWidget*>();if(!pages||pages->count()!=6||pages->tabText(5)!="Earnings")return 2;
 auto* nav=view->findChild<QFrame*>("horizonNavigation");if(!nav||!outer->tabBar()->isHidden())return 3;
 auto* group=nav->findChild<QButtonGroup*>();if(!group||group->buttons().size()!=3)return 4;
 for(int i=0;i<3;++i){group->button(i)->click();app.processEvents();if(outer->currentIndex()!=i)return 5;}
 const QStringList expected{"Wallet","Explorer","Vanity"};for(int i=0;i<expected.size();++i)if(outer->tabText(i)!=expected[i])return 11;
 auto* network=view->findChild<QTabWidget*>("pgn-wallet-network-tabs");if(!network||network->count()!=4||network->tabText(3)!="Audit reports"||network->findChild<QWidget*>("pgn-wallet-difficulty-history")||network->tabText(0)!="Block Explorer"||network->tabText(1)!="Peers"||network->tabText(2)!="Console"||!network->findChild<QTableWidget*>("pgn-wallet-peers")||!network->findChild<QLineEdit*>("pgn-console-method")||!network->findChild<QPushButton*>("pgn-console-execute"))return 12;
 bool placeholder=false;for(auto* label:account->findChildren<QLabel*>())if(label->text()==QString::fromUtf8("— PGN"))placeholder=true;
 if(!placeholder||QFileInfo::exists(empty.path()+"/data/runtime/wallet-owned.json"))return 6;
 {
  // Readable wallet: one large balance, one filled button on the page, nothing under 12 px, and a reason for the dashes.
  auto* available=account->findChild<QLabel*>("pgn-wallet-balance-available");auto* hint=account->findChild<QLabel*>("pgn-wallet-balance-hint");
  auto* send=account->findChild<QPushButton*>("pgn-wallet-go-send");auto* receive=account->findChild<QPushButton*>("pgn-wallet-go-receive");
  if(!available||!hint||!send||!receive)return 17;
  available->ensurePolished();
  if(QFontInfo(available->font()).pixelSize()<48||available->text()!=QString::fromUtf8("— PGN")||!hint->text().contains("Waiting for the node"))return 18;
  for(auto* label:account->findChildren<QLabel*>()){label->ensurePolished();if(QFontInfo(label->font()).pixelSize()<12){std::cerr<<"small label "<<label->text().toStdString()<<"\n";return 19;}}
  int filled=0;
  for(auto* button:account->findChildren<QPushButton*>()){
   button->ensurePolished();if(QFontInfo(button->font()).pixelSize()<12){std::cerr<<"small button "<<button->text().toStdString()<<"\n";return 20;}
   if(button->property("pgn_primary").toBool()&&pages->widget(0)->isAncestorOf(button))++filled;
  }
  if(filled!=1||!send->property("pgn_primary").toBool()||receive->property("pgn_primary").toBool())return 21;
  for(const char* name:{"pgn-wallet-history-empty","pgn-wallet-addresses-empty","pgn-wallet-send-available"})if(!account->findChild<QLabel*>(name))return 22;
 }
 for(auto* input:account->findChildren<QLineEdit*>())if(input->placeholderText().contains("Select an address")&&!input->isReadOnly())return 7;
 outer->setCurrentIndex(0);app.processEvents();
 auto* walletPages=view->findChild<QStackedWidget*>("pgn-wallet-pages");auto* manage=view->findChild<QPushButton*>("pgn-wallet-manage");auto* back=view->findChild<QPushButton*>("pgn-wallet-overview");auto* management=view->findChild<QWidget*>("pgn-wallet-management");
 if(!walletPages||!manage||!back||!management||walletPages->currentIndex()!=1||!management->isVisible()||manage->isVisible())return 8;
 back->click();app.processEvents();if(walletPages->currentIndex()!=0||management->isVisible()||!account->isVisible())return 10;
 manage->click();app.processEvents();if(walletPages->currentIndex()!=1||!management->isVisible()||account->isVisible())return 9;
 pages->setCurrentIndex(1);
 pgn::ui::showWalletNetworkChart(view.get());
 app.processEvents();
 if(walletPages->currentIndex()!=0||pages->currentIndex()!=0||
     !view->findChild<QWidget*>("pgn-wallet-network-chart")->isVisible())return 14;
 pages->setCurrentIndex(1);
 pgn::ui::showWalletNetworkChart(view.get());
 if(pages->currentIndex()!=0)return 15;
 QWidget networkWork;
 pgn::ui::openWalletAuditExplorer(view.get(),&networkWork);
 pgn::ui::openWalletAuditExplorer(view.get(),&networkWork);
 auto dialogs=networkWork.findChildren<QDialog*>("pgn-network-audit-explorer-dialog",Qt::FindDirectChildrenOnly);
 if(dialogs.size()!=1||!dialogs.front()->findChild<QWidget*>("pgn-audit-explorer")||
     !dialogs.front()->findChild<QWidget*>("pgn-audit-registry-table"))return 13;
 dialogs.front()->close();
 if(argc>1)view->grab().save(QString::fromLocal8Bit(argv[1]));
 view.reset();
 dialogs.front()->show();
 app.processEvents();
 auto* browser=dialogs.front()->findChild<QWidget*>("pgn-audit-explorer");
 if(!browser||!browser->isVisible())return 16;
 std::cout<<"WALLET_NATIVE_HORIZON_PASS: actual three-workspace/four-account widget tree, shared navigation, absent Core holds operations and unknown balances, no process/window/key/node created\n";return 0;
}
