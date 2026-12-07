#include "social/social_mining_operator.h"
#include <iostream>
#include <stdexcept>
using namespace pgn::social;
static void need(bool value,const char* what){if(!value)throw std::runtime_error(what);}
int main(){
 // Robert's Light Miner (7 December 2026): the leaderboard showed 62cef580... for his 46a0... script.
 const QString robert="tpgn1qg6syqh5czgxe3q5lg3pulsf8hjvqygwh0x23vj";
 const QString robertScript="001446a0405e98120d98829f4443cfc127bc980221d7";
 need(segwitV0Script(robert)==robertScript,"Robert's address decodes to his script");
 need(miningOperatorId(robertScript)=="62cef58058d5dffba2c13f8be58f71e6a6e8c5c6e0fb7a5a0e84e80917430c81","Robert's leaderboard identity");
 // ALEX's mining-address.json.
 need(segwitV0Script("tpgn1q0f72mhnxda6sm8tw96df3g90laap0d0spga63j")=="00147a7cadde666f750d9d6e2e9a98a0afff7a17b5f0","ALEX's address");
 need(miningOperatorId("00147a7cadde666f750d9d6e2e9a98a0afff7a17b5f0").startsWith("b66a8142dda132ba"),"ALEX's leaderboard identity");
 need(segwitV0Script(robert.toUpper())==robertScript,"upper case is the same address");
 QString mixed=robert;mixed[6]=mixed[6].toUpper();need(segwitV0Script(mixed).isEmpty(),"mixed case refused");
 QString typo=robert;typo[10]=typo[10]==u'q'?u'p':u'q';need(segwitV0Script(typo).isEmpty(),"one changed character breaks the checksum");
 need(segwitV0Script("bc1qg6syqh5czgxe3q5lg3pulsf8hjvqygwh0x23vj").isEmpty(),"other prefix refused");
 need(segwitV0Script("tpgn1qg6syqh5czgxe3q5lg3pulsf8hjvqygwh0x23vb").isEmpty(),"bad checksum refused");
 need(segwitV0Script("tpgn1qg6syqh5czgxe3q5lg3pulsf8hjvqygwh0x23vjo").isEmpty(),"character outside the alphabet refused");
 need(segwitV0Script("tpgnAbCdEfGhJkLmNpQrStUvWxYz123456").isEmpty(),"legacy base58 address has no segwit script");
 need(segwitV0Script({}).isEmpty()&&miningOperatorId({}).isEmpty()&&miningOperatorId("0014zz").isEmpty()&&miningOperatorId("001").isEmpty(),"empty or malformed input");
 std::cout<<"PASS mining operator: segwit v0 testnet addresses decode to their script, the leaderboard identity is SHA-256 of it, malformed input refused\n";
}
