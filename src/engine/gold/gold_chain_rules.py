"""Gold ticket and audit rules per genesis: the engine mirror of Core pgn/gold_chain_rules.h.

A genesis that is not listed keeps the genesis issuer rules, exactly as before.
The next genesis is added here and in the Core table together; a test pins both.
"""

from dataclasses import dataclass

from ticket_intent import _id, _tagged_hash

GENESIS_ISSUERS = "genesis_issuers"
SELF_RESERVATION = "self_reservation"
DRAWN_RECENT_WORK = "drawn_recent_work"


@dataclass(frozen=True)
class GoldChainRules:
    tickets: str = GENESIS_ISSUERS
    self_window: int = 0
    audits: str = GENESIS_ISSUERS

    @property
    def self_reservation(self):
        return self.tickets == SELF_RESERVATION and self.self_window > 0


GENESIS_ISSUER_RULES = GoldChainRules()
SELF_RESERVATION_WINDOW = 400
SELF_RESERVATION_RULES = GoldChainRules(SELF_RESERVATION, SELF_RESERVATION_WINDOW, DRAWN_RECENT_WORK)

# Same order and values as GoldChainRuleTable in Core.
RULE_TABLE = (
    ("0ccd1f2349ed75f9cf4d0279871a204e107683e5baa1dd6641c4e6f08a25a17d", GENESIS_ISSUER_RULES),
    ("7c588b74c90e113ed32fcbe2f0ad9407e3b1d90ebe67b421cce2b35c2948e21f", GENESIS_ISSUER_RULES),
    ("2f1be60321fada24bfbdfb47a53569c427cf96b18deac635165114ec74233b60", GENESIS_ISSUER_RULES),
    ("710b38654faa9f45a759ef589e818839dcc775ceebe16f7830a306ed6f8fd314", GENESIS_ISSUER_RULES),
    ("6946ce3f375015d9d46be327f5039a1fd80f40a7bf0cc8c167d309232a2f66da", GENESIS_ISSUER_RULES),
    ("2a3185e952adac47d6b3859f89ebf5972bfa12ff62a5944f1d61659e2ae1d62b", GENESIS_ISSUER_RULES),
    ("42cb3b161536136ae224564dbbf02f760c8f79866f7bf4da5e28c7db338b0dbc", GENESIS_ISSUER_RULES),
    ("7fb1c946a860bba3202a2ff1624bc13eb957d6221a73b168dd216cd2ccdb870b", GENESIS_ISSUER_RULES),
)


def rules_for(genesis):
    for listed, rules in RULE_TABLE:
        if genesis == listed:
            return rules
    return GENESIS_ISSUER_RULES


def open_audit_seed(genesis, beacon, request, report):
    """Core GoldOpenAuditSeed: the samples of an audit on an issuer-free chain.

    The beacon is the block right after the claim block; neither the challenger
    nor the miner chooses it."""
    return _tagged_hash("PGN/GOLD/OPEN-AUDIT-SEED/1", _id(genesis) + _id(beacon) + _id(request) + _id(report))
