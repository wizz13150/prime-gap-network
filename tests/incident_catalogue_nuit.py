"""A27/A54 offline Gold. Production publication with a gzip catalogue and a simulated native boundary."""
from unittest.mock import patch

import test_gold_production_cycle as flow
import horizon_gold_candidates as candidates
import light_ticket_cycle as cycle


def prepare(owner):
    case = flow.ProductionCycle()
    case.setUp()
    owner.addCleanup(case.doCleanups)
    case.expire()
    # The upstream fixture normally scripts Gold selection. Run the actual selector over all pairs.
    owner.enterContext(patch.object(cycle, "qualified_gold_frontier", candidates.qualified_gold_frontier))
    owner.enterContext(patch.object(cycle, "first_qualified_gold", candidates.first_qualified_gold))
    f, p = case.f, case.p
    number = 1478
    f.g.window = [number]
    with patch.object(f.store.rng, "choice", side_effect=lambda pool: pool[pool.index(number)]):
        piece = f.service.reserve(f.now)
    owner.assertEqual(piece.range, number)
    ticket = flow._tagged_hash("PGN/TICKET-LANE-TICKET/1", flow._id(piece.request))
    start = 150_000_000_000_000_000_000 + number * 250_000_000_000_000
    p.work.update(range=number, request_id=piece.request, ticket=ticket,
                  start=str(start), length="250000000000000", assigned_ticket=piece.lease_wire(),
                  target_numerator="55", target_denominator="2")
    # Two synthetic eligible Golds and two near misses. No primality or native proof claim.
    lo, gap = flow.GAPS[number]
    pairs = [(lo + 8000, 1302), (lo, gap), (lo + 6000, 1220), (lo + 3000, 1176)]
    best = [dict(lower_prime=str(n), upper_prime=str(n + g), gap=g) for n, g in pairs]
    body = p.computed["body"]
    body.update(start=str(start), end=str(start + int(p.work["length"])), positions=p.work["length"],
                ticket_id=ticket, counts=list(map(str, flow.COUNTS)), best=best)
    p.computed["sha256"] = flow.digest(body)
    p.sealed = flow.seal_report(p.computed, p.work)
    p.folder = p.root / "tickets" / ticket
    p.folder.mkdir(parents=True, exist_ok=True)
    p.source = p.folder / "network-report.json"
    p.source.write_bytes(flow.canonical_bytes(p.sealed))
    p.journal = p.root / "gold-followups" / (piece.request + ".json")
    p.archive()
    p.builder.side_effect = lambda builder, work, computed, lower: dict(p.evidence, lower_prime=lower)
    proof = b"\x6a" + flow.gold_publication.push(b"PGNPROOF-UNAPPROVED-1")
    proof += flow.gold_publication.push(flow.gold_publication.SCIENCE_BLOCK + flow._id(piece.request))
    flow.gold_publication.assemble.return_value = proof.hex()
    p.client.gold_followup_head = f.g.tip
    return case, piece, sorted(pairs)


def restart(case):
    p = case.p
    p.miner = flow.LightTicketCycle(p.client, actor="offline", actor_script=flow.exp.ALICE, state=p.root,
                                    sign=lambda msg: flow.exp.sign(flow.exp.ALICE, msg))
    p.miner.verify = case.verify
    p.miner.count_proof_helper = "offline"
    case.fixture.handoff = flow.audit.CompactAuditHandoff(
        p.miner, None, case.verify, lambda note: None, rosette_builder="offline")
    return case.fixture.handoff
