// Copyright (c) 2026 The PGN developers
// Distributed under the MIT software license; see COPYING.
#include <pgn/social.h>
#include <rpc/protocol.h>
#include <rpc/request.h>
#include <rpc/server.h>
#include <rpc/util.h>

namespace {
RPCMethod getpgnprofilebinding(){
 return RPCMethod{"getpgnprofilebinding","Read the signed public activity-profile association of an exact native operator.",{
  {"operator_id",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Exact native operator"}},
  RPCResult{RPCResult::Type::OBJ_DYN,"","Current attribution",{{RPCResult::Type::ELISION,"field","Snapshot and association state"}}},
  RPCExamples{""},[](const RPCMethod&,const JSONRPCRequest& request)->UniValue{
   if(request.params[0].isNull()||!request.params[0].isStr())
    throw JSONRPCError(RPC_INVALID_PARAMETER,"Canonical native operator required");
   const auto op=request.params[0].get_str();
   if(op.size()!=64||op.find_first_not_of("0123456789abcdef")!=std::string::npos)
    throw JSONRPCError(RPC_INVALID_PARAMETER,"Canonical native operator required");
   return pgn::social::ActivityProfileHead(op);
  }};
}
RPCMethod submitsocialevent() {
  return RPCMethod{
      "submitsocialevent",
      "Queue one bounded off-chain signed Social chat/receipt. accepted_local "
      "means durable here, not recipient delivery. No wallet key or client "
      "username accepted.",
      {{"canonical_message", RPCArg::Type::STR, RPCArg::Optional::NO,
        "Exact domain-separated canonical source"},
       {"signature", RPCArg::Type::STR, RPCArg::Optional::NO,
        "Native BIP322 SIMPLE proof"}},
      RPCResult{RPCResult::Type::OBJ_DYN,
                "",
                "Explicit queue/commit state",
                {{RPCResult::Type::ELISION, "field", "State and provenance"}}},
      RPCExamples{""},
      [](const RPCMethod &, const JSONRPCRequest &request) -> UniValue {
        if (request.params[0].isNull() || !request.params[0].isStr() ||
            request.params[1].isNull() || !request.params[1].isStr())
          throw JSONRPCError(RPC_INVALID_PARAMETER,
                             "Canonical Social message and signature required");
        return pgn::social::Submit(request.params[0].get_str(),
                                   request.params[1].get_str());
      }};
}
RPCMethod getsocialevents() {
  return RPCMethod{
      "getsocialevents",
      "Read a bounded page of natively verified off-chain Social records. "
      "Cursor is local to this store generation; reset and pruning are "
      "explicit.",
      {{"generation", RPCArg::Type::STR, RPCArg::Default{""},
        "Previous store generation, or empty for first read"},
       {"cursor", RPCArg::Type::NUM, RPCArg::Default{0},
        "Last local sequence read"},
       {"limit", RPCArg::Type::NUM, RPCArg::Default{50},
        "One through50; total response records also bounded24KiB"}},
      RPCResult{RPCResult::Type::OBJ_DYN,
                "",
                "Verified records and next cursor",
                {{RPCResult::Type::ELISION, "field", "Page and provenance"}}},
      RPCExamples{""},
      [](const RPCMethod &, const JSONRPCRequest &request) -> UniValue {
        const auto generation = request.params[0].isNull()
                                    ? std::string{}
                                    : request.params[0].get_str();
        const auto cursor = request.params[1].isNull()
                                ? 0
                                : request.params[1].getInt<int64_t>();
        const auto limit =
            request.params[2].isNull() ? 50 : request.params[2].getInt<int>();
        if (generation.size() > 64 || cursor < 0 || limit < 1 || limit > 50)
          throw JSONRPCError(RPC_INVALID_PARAMETER,
                             "Bounded Social cursor/page required");
        try {
          return pgn::social::Events(generation, uint64_t(cursor),
                                     unsigned(limit));
        } catch (const std::exception &error) {
          throw JSONRPCError(RPC_MISC_ERROR, error.what());
        }
      }};
}
RPCMethod getsocialpeers() {
  return RPCMethod{
      "getsocialpeers",
      "Read matching-capability PGN relay links and Social-only queue state. "
      "Relay peers are not authenticated wallet users, online miners or "
      "moderator identities.",
      {},
      RPCResult{RPCResult::Type::OBJ_DYN,
                "",
                "Local relay state",
                {{RPCResult::Type::ELISION, "field", "Capabilities and queue"}}},
      RPCExamples{""},
      [](const RPCMethod &, const JSONRPCRequest &) -> UniValue {
        return pgn::social::Peers();
      }};
}
RPCMethod submitsocialdisplaylink(){
 return RPCMethod{"submitsocialdisplaylink","Admit one signed current-display association or withdrawal off chain. No moderator right, Native inclusion or recipient delivery follows from accepted_local.",
 {{"certificate",RPCArg::Type::STR,RPCArg::Optional::NO,"Canonical existing V2 certificate with explicit BIP322 consent"},
  {"name_opening",RPCArg::Type::OBJ,RPCArg::Optional::OMITTED,"Optional public name already committed by those consent signatures",{
    {"name_b64",RPCArg::Type::STR,RPCArg::Optional::NO,"Canonical UTF-8 name encoded as Base64"},
    {"salt",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Exact 32-byte opening salt"}
  }}},
 RPCResult{RPCResult::Type::OBJ_DYN,"","Bounded asynchronous display admission",{{RPCResult::Type::ELISION,"field","State, ID and reason"}}},RPCExamples{""},
 [](const RPCMethod&,const JSONRPCRequest& request)->UniValue{
  if(request.params[0].isNull()||!request.params[0].isStr()||
     (!request.params[1].isNull()&&!request.params[1].isObject()))
   throw JSONRPCError(RPC_INVALID_PARAMETER,"Canonical display certificate required");
  return pgn::social::SubmitDisplayLink(request.params[0].get_str(),request.params[1]);
 }};
}
RPCMethod getsocialdisplaylinks(){
 return RPCMethod{"getsocialdisplaylinks","Read at most100 current display names, bound to Native snapshot and explicit S/K consent. Invalid entries do not authorize or block others. Names grant no roles.",
 {{"social_scripts",RPCArg::Type::ARR,RPCArg::Optional::NO,"One through100 exact Social scripts, or Native operator IDs when leaderboard_tip is supplied",{{"social_script",RPCArg::Type::STR,RPCArg::Optional::NO,"Public Social script or Native operator ID"}}},
  {"leaderboard_tip",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Exact current Native tip for names without leaderboard statistics"}},
 RPCResult{RPCResult::Type::OBJ_DYN,"","Current-display-only projection; loading/unavailable explicit",{{RPCResult::Type::ELISION,"field","Snapshot, per-input state and provenance"}}},RPCExamples{""},
 [](const RPCMethod&,const JSONRPCRequest& request)->UniValue{
  if(request.params[0].isNull()||!request.params[0].isArray()||
     (!request.params[1].isNull()&&!request.params[1].isStr()))
   throw JSONRPCError(RPC_INVALID_PARAMETER,"One through100 display targets required");
  const auto& values=request.params[0].get_array();if(values.empty()||values.size()>100)throw JSONRPCError(RPC_INVALID_PARAMETER,"One through100 display targets required");
  std::vector<std::string> scripts;for(const auto& value:values.getValues()){const auto script=value.isStr()?value.get_str():std::string{};scripts.push_back(script.size()<=256?script:std::string{});}
  if(!request.params[1].isNull())return pgn::social::DisplayOperatorNames(scripts,request.params[1].get_str());
  return pgn::social::DisplayLinks(scripts);
 }};
}
} // namespace
void RegisterPgnSocialRPCCommands(CRPCTable &table) {
  static const CRPCCommand commands[]{{"social", &submitsocialevent},
                                      {"social", &getsocialevents},
                                      {"social", &getsocialpeers},
      {"social", &submitsocialdisplaylink},
      {"social", &getsocialdisplaylinks},
      {"social", &getpgnprofilebinding}};
  for (const auto &command : commands)
    table.appendCommand(command.name, &command);
}
