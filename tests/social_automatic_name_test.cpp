#include "social/social_automatic_name.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QEventLoop>
#include <iostream>
using namespace pgn::social;
static int checks{};
static void need(bool ok,const char* what){if(!ok){std::cerr<<"FAIL "<<what<<'\n';std::exit(1);}++checks;}
static void settle(AutomaticPublicName& name){QElapsedTimer t;t.start();while(name.busy()&&t.elapsed()<3000)QCoreApplication::processEvents(QEventLoop::AllEvents,10);need(!name.busy(),"bounded completion");}
struct Fixture {
 Identity identity{QString(64,'a'),"0014"+QString(40,'b')};QString native="0014"+QString(40,'c'),state="unlinked";
 QString head,shownName,anchor=QString(64,'e');int height{-1};
 int reads{},signs{},submits{},prepares{};bool uncertain{};QByteArray submitted;QString packetId;
 PublicDisplayRpc rpc(){return [this](QString method,QJsonArray,auto done){++reads;
  if(method=="validateaddress")done(QJsonObject{{"isvalid",true},{"scriptPubKey",native}},{});
  else if(method=="getblockhash")done(anchor,{});
  else done(QJsonObject{{"schema","PGN_SOCIAL_CURRENT_DISPLAY_1"},{"genesis",identity.genesis},{"current_display_only",true},{"height",height},{"permissions_granted",false},{"results",QJsonArray{QJsonObject{{"social_script",identity.subject},{"complete",true},{"state",state},{"operator_script",native},{"certificate_id",head},{"display_name",shownName}}}}},{});
 };}
 NameLinkServices services(){NameLinkServices services;services.currentDisplayOnly=true;
  services.prepare=[this](NameLinkIntent intent,QByteArray source,auto done){++prepares;
   if(source.isEmpty())source=canonical(QJsonObject{{"statement",QJsonObject{{"v",2},{"genesis",identity.genesis},{"origin","pgn-social://"+identity.genesis},{"scope","display_link_for_script_history"},{"action","bind"},{"social_script",identity.subject},{"operator_script",native},{"operator_id",QString(64,'d')},{"anchor_hash",QString(64,'e')},{"anchor_height",9},{"previous_link",intent.previousHead},{"nonce",QString(64,'f')}}},{"social_proof",""},{"operator_proof",""},{"authorizer_script",""},{"authorization_proof",""}});
   if(!intent.nameOpening.isEmpty()){auto root=QJsonDocument::fromJson(source).object();auto statement=root["statement"].toObject();statement["nonce"]=nameOpeningNonce(statement,intent.nameOpening);root["statement"]=statement;source=canonical(root);}
   NameLinkPacket packet;need(decodeNameLinkPacket(source,identity.genesis,packet).isEmpty(),"valid protocol fixture");packetId=packet.id;
   done(NameLinkPrepared{packet,intent.nameOpening.isEmpty()?QString("Verified public alias"):nameOpeningLabel(packet.statement,intent.nameOpening),QString(64,'e'),9,!packet.certificate["social_proof"].toString().isEmpty(),!packet.certificate["operator_proof"].toString().isEmpty(),false,false,false},{});
  };
  services.sign=[this](NameLinkIntent intent,NameLinkSide side,QString script,QByteArray,auto done){++signs;need(intent.session==identity&&script==(side==NameLinkSide::Native?native:identity.subject),"exact configured identity and side");done("cHJvb2Y=",{});};
  services.submit=[this](NameLinkIntent,QByteArray source,auto done){++submits;submitted=source;if(uncertain){done({},"reply lost");return;}done(QJsonObject{{"schema","PGN_SOCIAL_DISPLAY_SUBMIT_2"},{"genesis",identity.genesis},{"event_id",packetId},{"permissions_granted",false},{"state","verified_local"}},{});};return services;
 }
};
int main(int argc,char** argv){QCoreApplication app(argc,argv);QTemporaryDir root;need(root.isValid(),"isolated directory");
 {Fixture f;AutomaticPublicName name(f.rpc(),f.services(),f.identity,root.path()+"/fresh.json");QString status;name.changed=[&](QString s,QString){status=s;};name.ensure("configured-address");settle(name);need(status=="active"&&f.signs==2&&f.submits==1,"automatic name without a dialog, two proofs and one submission");const auto reads=f.reads;for(int i=0;i<100;++i)name.ensure("configured-address");need(f.reads==reads&&f.signs==2&&f.submits==1,"successful name creates no repetitive network work");}
 {Fixture f;AutomaticPublicName name(f.rpc(),f.services(),f.identity,root.path()+"/unnamed.json");name.requireName();QString status;name.changed=[&](QString s,QString){status=s;};name.ensure("configured-address");settle(name);need(status=="unnamed"&&f.prepares==0&&f.signs==0&&f.submits==0,"no association without a confirmed name");}
 for(const auto state:{"linked","withdrawn","conflict"}){Fixture f;f.state=state;AutomaticPublicName name(f.rpc(),f.services(),f.identity,root.path()+"/"+state+".json");name.ensure("configured-address");settle(name);need(f.prepares==0&&f.signs==0&&f.submits==0,"existing links, withdrawals and conflicts are never replaced");}
 {Fixture f;f.uncertain=true;const auto path=root.path()+"/retry.json";QByteArray first;
  {AutomaticPublicName name(f.rpc(),f.services(),f.identity,path);name.ensure("configured-address");settle(name);first=f.submitted;need(f.signs==2&&f.submits==1&&!first.isEmpty(),"uncertain complete packet saved");}
  f.uncertain=false;{AutomaticPublicName name(f.rpc(),f.services(),f.identity,path);name.ensure("configured-address");settle(name);need(f.signs==2&&f.submits==2&&f.submitted==first,"restart reuses byte-identical signed packet without signing again");}
 }
 {// Another name confirmed in PROFILE renames the same identity: the new consent follows the one shown, once.
  Fixture f;f.state="linked";f.head=QString(64,'9');f.shownName="wizz-rtx";const auto path=root.path()+"/rename.json";
  {AutomaticPublicName name(f.rpc(),f.services(),f.identity,path);QString status;name.changed=[&](QString s,QString){status=s;};
   name.setPublicProfileName("wizz-rtx");name.ensure("configured-address");settle(name);need(status=="existing"&&f.submits==0,"the name already shown is left alone");
   name.setPublicProfileName("Wizz");name.ensure("configured-address");settle(name);need(status=="active"&&f.signs==2&&f.submits==1,"another confirmed name is signed by both keys and sent");
   NameLinkPacket packet;need(decodeNameLinkPacket(f.submitted,f.identity.genesis,packet).isEmpty()&&packet.previous==f.head&&packet.nativeScript==f.native&&packet.socialScript==f.identity.subject,"the new name follows the one shown, same miner and same profile");
   f.head=f.packetId;f.shownName="Wizz";}
  {AutomaticPublicName name(f.rpc(),f.services(),f.identity,path);QString shown;name.shown=[&](QString s){shown=s;};name.setPublicProfileName("Wizz");name.ensure("configured-address");settle(name);need(f.submits==1&&shown=="Wizz","the new name, once shown, is never sent again");
   name.setPublicProfileName("Wizz 2");name.ensure("configured-address");settle(name);need(f.submits==2,"a second change works too, past the consent kept from the first");}
  Fixture other;other.state="linked";other.head=QString(64,'9');other.shownName="first";const auto miner=other.native;auto rpc=other.rpc();
  auto foreign=[&](QString method,QJsonArray args,auto done){rpc(method,args,[&,method,done](QJsonValue value,QString error){if(method!="validateaddress"&&method!="getblockhash"){auto root=value.toObject();auto rows=root["results"].toArray();auto row=rows[0].toObject();row["operator_script"]="0014"+QString(40,'8');rows[0]=row;root["results"]=rows;value=root;}done(value,error);});};
  AutomaticPublicName name(foreign,other.services(),other.identity,root.path()+"/foreign.json");name.setPublicProfileName("second");name.ensure("configured-address");settle(name);NameLinkPacket mine;need(other.submits==1&&decodeNameLinkPacket(other.submitted,other.identity.genesis,mine).isEmpty()&&mine.previous==other.head&&mine.nativeScript==miner,"a name signed with an older payment address of this profile changes, signed by today's address");
  // The consent kept here is an old one, for another payment address: it does not keep the name of today's address from changing.
  Fixture old;const auto today=old.native,kept=root.path()+"/old.json";old.native="0014"+QString(40,'8');
  {AutomaticPublicName a(old.rpc(),old.services(),old.identity,kept);a.setPublicProfileName("second");a.ensure("configured-address");settle(a);need(old.submits==1,"named with the old address");}
  old.native=today;old.state="linked";old.head=QString(64,'9');old.shownName="first";
  {AutomaticPublicName a(old.rpc(),old.services(),old.identity,kept);a.setPublicProfileName("second");a.ensure("configured-address");settle(a);NameLinkPacket sent;need(old.submits==2&&decodeNameLinkPacket(old.submitted,old.identity.genesis,sent).isEmpty()&&sent.previous==old.head&&sent.nativeScript==today,"the name of today's address changes");}
  // Two computers of one miner, two names: each confirmed name goes out once, whatever the restarts.
  Fixture two;two.state="linked";two.head=QString(64,'9');two.shownName="first";const auto pc=root.path()+"/two.json";
  {AutomaticPublicName a(two.rpc(),two.services(),two.identity,pc);a.setPublicProfileName("X");a.ensure("configured-address");settle(a);need(two.submits==1,"the first computer sends its name");}
  two.head=QString(64,'7');two.shownName="Y"; // the other computer renamed it since
  for(int i=0;i<3;++i){AutomaticPublicName a(two.rpc(),two.services(),two.identity,pc);QString status;a.changed=[&](QString s,QString){status=s;};a.setPublicProfileName("X");a.ensure("configured-address");settle(a);need(two.submits==1&&status=="existing","the name chosen last on the other computer stays, restart after restart");}
  // The other computer sends its own while this one signs: nothing is completed, no two consents follow the same one.
  Fixture race;race.state="linked";race.head=QString(64,'9');race.shownName="first";auto services=race.services();const auto sign=services.sign;
  services.sign=[&](NameLinkIntent intent,NameLinkSide side,QString script,QByteArray challenge,auto done){if(side==NameLinkSide::Native){race.head=QString(64,'7');race.shownName="Y";}sign(intent,side,script,challenge,done);};
  {AutomaticPublicName a(race.rpc(),services,race.identity,root.path()+"/race.json");a.setPublicProfileName("X");a.ensure("configured-address");settle(a);need(race.submits==0&&race.signs==1,"the network is read again before the second signature");}
  // The registry lost the names: on the same chain it waits for them, on a rebuilt chain the name is signed again as a first one.
  Fixture lost;lost.state="linked";lost.head=QString(64,'9');lost.shownName="first";const auto file=root.path()+"/lost.json";
  {AutomaticPublicName a(lost.rpc(),lost.services(),lost.identity,file);a.setPublicProfileName("X");a.ensure("configured-address");settle(a);need(lost.submits==1,"renamed");}
  lost.state="unlinked";lost.head.clear();lost.shownName.clear();lost.height=20;
  {AutomaticPublicName a(lost.rpc(),lost.services(),lost.identity,file);a.setPublicProfileName("X");a.ensure("configured-address");settle(a);need(lost.submits==1&&lost.signs==2,"no second first name while the chain is the same");}
  lost.anchor=QString(64,'1');
  {AutomaticPublicName a(lost.rpc(),lost.services(),lost.identity,file);a.setPublicProfileName("X");a.ensure("configured-address");settle(a);NameLinkPacket again;need(lost.submits==2&&decodeNameLinkPacket(lost.submitted,lost.identity.genesis,again).isEmpty()&&again.previous==QString(64,'0'),"on a rebuilt chain the name is published again");}
 }
 {Fixture f;const auto path=root.path()+"/unwritable";QDir().mkpath(path);AutomaticPublicName name(f.rpc(),f.services(),f.identity,path);name.ensure("configured-address");settle(name);need(f.signs==0&&f.submits==0,"failed durable save prevents signatures and publication");}
 {Fixture f;auto rpc=[](QString,QJsonArray,auto done){done(QJsonObject{{"isvalid",false}},{});};AutomaticPublicName name(rpc,f.services(),f.identity,root.path()+"/invalid.json");name.ensure("invalid-address");settle(name);need(f.signs==0&&f.submits==0,"invalid mining identity remains unchanged");}
 {Fixture f;std::function<void(QJsonValue,QString)> late;auto rpc=[&](QString,QJsonArray,auto done){late=done;};auto* name=new AutomaticPublicName(rpc,f.services(),f.identity,root.path()+"/late.json");name->ensure("configured-address");delete name;late(QJsonObject{{"isvalid",true},{"scriptPubKey",f.native}},{});need(f.signs==0&&f.submits==0,"late reply after wallet/session destruction cannot sign");}
 std::cout<<"PASS automatic public names: exact proof, no dialog, no repeated work, restart replay, explicit withdrawal and lifetime guards; checks="<<checks<<'\n';
}
