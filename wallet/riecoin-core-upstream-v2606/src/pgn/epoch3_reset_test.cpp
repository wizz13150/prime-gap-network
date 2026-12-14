#undef NDEBUG
#include <pgn/testnet_definition.h>
#include <pgn/base_main_definition.h>
#include <pgn/testnet_service_activation.h>
#include <pgn/audit_operator_policy.h>
#include <pgn/native_hourly_activation.h>
#include <pgn/gold_chain_rules.h>
#include <pgn/profile_policy_codec_internal.h>
#include <util/translation.h>
#include <iostream>
#include <stdexcept>
extern const TranslateFn G_TRANSLATION_FUN=[](const char* text){return std::string(text);};
using namespace pgn::core;
static void need(bool yes,const char* reason){if(!yes)throw std::runtime_error(reason);}
int main(){try{
 const auto epoch=BuildPgnTestnetDefinition();
 need(NativeMainParameterDefinitionValid(epoch),"Invalid native epoch definition");
 need(epoch.pinned_genesis.GetHex()=="61589578f155ffb8dd337592e76a11519a726e7154845296afd6a4e18180b37c","Native genesis differs from independently reconstructed wire");
 need(epoch.magic==MessageStartChars{0xb1,0xe6,0x45,0x84}&&epoch.peer_port==31569&&epoch.rpc_port==31570,"Epoch network isolation changed");
 const auto target=ReadPinnedNativeRetarget(epoch.genesis,epoch.pinned_genesis,epoch.policy);
 need(target.policy&&target.policy->initial_q16==1802240&&target.policy->minimum_q16==1802240,"27.5 initial/floor not pinned in genesis");
 std::optional<ScienceVerificationDefinition> science;
 for(const auto& output:epoch.genesis.vtx.front()->vout){auto at=output.scriptPubKey.begin();opcodetype op;Bytes tag,payload;
  if(output.scriptPubKey.GetOp(at,op)&&op==OP_RETURN&&output.scriptPubKey.GetOp(at,op,tag)&&tag==Bytes{SciencePolicyEnvelopeTag.begin(),SciencePolicyEnvelopeTag.end()}&&output.scriptPubKey.GetOp(at,op,payload))
   science=science_policy_codec::Decode(payload,{0,epoch.policy.maximum_payload_bytes,epoch.policy.maximum_integer_bytes,0});
 }
 need(science&&science->evidence.target_numerator*65536==Integer{target.policy->initial_q16}*science->evidence.target_denominator,"Scientific proof threshold differs from the genesis controller");
 const auto rules=GoldChainRulesFor(epoch.pinned_genesis);
 need(rules==WeeklyAuditGoldRules&&rules.SelfReservation()&&rules.ledger_audit_pay&&rules.audit_pay_seconds==604800&&rules.hourly_target_from==1797012000,"Gold testnet rules changed");
 need(ReportAuditsActive(rules,1)&&!HourlyGoldTargetActive(rules,1797011999)&&HourlyGoldTargetActive(rules,1797012000),"Gold testnet activation boundary changed");
 need(!PgnTestnetServiceActivation(epoch.pinned_genesis)&&!ConfiguredNativeHourlyMerit(epoch.pinned_genesis)&&!ConfiguredNativeAuditOperatorRules(epoch.pinned_genesis),"Legacy epoch3 activation contaminated the Gold testnet");
 const auto old=*uint256::FromHex("0ccd1f2349ed75f9cf4d0279871a204e107683e5baa1dd6641c4e6f08a25a17d");
 need(!ConfiguredNativeHourlyMerit(old)&&ConfiguredNativeAuditOperatorRules(old)->activation_height==16640,"Old history was reinterpreted");
 const auto epoch3=*uint256::FromHex("710b38654faa9f45a759ef589e818839dcc775ceebe16f7830a306ed6f8fd314");
 need(PgnTestnetServiceActivation(epoch3).has_value()&&ConfiguredNativeHourlyMerit(epoch3).has_value()&&ConfiguredNativeAuditOperatorRules(epoch3)->activation_height==1,"Prior epoch history changed");
 need(GoldChainRulesFor(epoch3)==GenesisIssuerGoldRules,"Prior epoch rules changed");
 const auto main=BuildBaseMainDefinition();
 need(!PgnTestnetServiceActivation(main.pinned_genesis)&&!ConfiguredNativeHourlyMerit(main.pinned_genesis)&&!ConfiguredNativeAuditOperatorRules(main.pinned_genesis),"Mainnet rule contamination");
 need(GoldChainRulesFor(main.pinned_genesis)==GenesisIssuerGoldRules,"Mainnet Gold rules contaminated");
 std::cout<<"{\"PASS\":true,\"fresh_genesis\":\"61589578f155ffb8dd337592e76a11519a726e7154845296afd6a4e18180b37c\",\"initial_and_floor\":27.5,\"weekly_hourly_gold_rules\":true,\"old_history_unchanged\":true,\"mainnet_unchanged\":true}\n";
 return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
