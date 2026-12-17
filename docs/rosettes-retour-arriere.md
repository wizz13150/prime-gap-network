# Rosettes : la règle d'avant, la règle du 17 décembre 2026, et comment revenir en arrière

Une rosette est un quasi-coup Silver, Bronze ou Rust. Robert a demandé ce changement le 17 décembre 2026. Alex l'a
confirmé le même soir, à condition qu'il soit réversible.

Ce qui ne change pas : le partage 171 / 32 / 24 / 8 par Gold, le paiement au propriétaire du rapport, les parts égales
par couleur, le report d'un pot vide et l'interdiction de payer deux fois le même écart.

## La règle d'avant

Spécification fonctionnelle du 12 novembre (`mining_reward_system_functional_specification.pdf`), section 9 :

> All rosettes in a range containing multiple golds are processed with that range's first gold. Do not split those
> rosettes between its golds or pay them again at its second gold.

Comportement exact de la Beta 130 (`6741a5da`) :

- Les rosettes restent sur le nœud de leur trouveur. Seul un Gold publié par ce nœud peut les porter.
- Le premier Gold d'une plage porte les rosettes en attente sur ce nœud, dans la limite d'octets du bloc. Elles sont
  prises dans l'ordre de l'identifiant de leur écart, pas par ancienneté.
- Les Golds suivants de la même plage n'en portent aucune.
- Les rosettes d'une plage ne partent pas avec le premier Gold de cette plage : le Core ne les accepte qu'une fois
  l'audit de la plage dans un bloc. Elles attendent que ce même nœud trouve un Gold dans une autre plage. Sur ce point,
  la 130 s'écarte déjà de la section 9.
- Le Core refuse les rosettes d'un ticket audité sans Gold. Le mineur les propose une fois, puis supprime leurs preuves.
  Elles ne sont jamais payées.

## La règle du 17 décembre, telle qu'elle est codée

Robert : « the rosettes go with the audited ranges between the nodes. They should not be separated. That way none can
get lost. »

1. **Les rosettes voyagent.** Chaque nœud transmet les siennes à ses voisins. Le voisin les fait vérifier par son propre
   Core, les garde sur disque et les transmet à son tour.
2. **Tout Gold les porte.** Le Gold suivant, quel que soit son mineur, porte toutes les rosettes en attente, les plus
   anciennes d'abord, dans la limite d'octets du bloc. Le reste attend le Gold d'après.
3. **Plusieurs Golds dans une plage.** Un Gold suivant de la même plage porte aussi des rosettes. Pour sa propre plage,
   il prend seulement celles situées avant lui (ordre des nombres premiers de départ).
4. **Tickets sans Gold.** À partir d'une hauteur fixée, le Core accepte aussi les rosettes des tickets audités sans Gold.
   Le mineur redonne alors, une seule fois, celles des tickets réglés avant cette hauteur. Cette hauteur vaut 0
   aujourd'hui : le point 4 est éteint. Les points 1 à 3 n'ont pas de hauteur et s'appliquent dès l'installation.

Limite qui reste : le premier Gold d'une plage ne peut toujours pas porter les rosettes de sa propre plage, pour la même
raison qu'avant. Elles partent avec le Gold suivant, de n'importe quel mineur. Dans l'exemple de Robert, la plage du Gold
est donc payée un Gold plus tard que les autres.

## Fichiers et fonctions changés

Commit `0927b409`, moteur seulement, points 1 à 3 :

| Fichier (`src/engine/gold`) | Fonctions |
|---|---|
| `relay_reports.py` | `encode_rosette`, `decode_rosette`, classe `RosetteKind`, `register_report_kinds` |
| `compact_gold_rosettes.py` | `claim_position`, `gold_position` ; dans `CompactGoldRosettes` : `held`, `room`, `check`, `receive`, `waiting`, `sweep`, `_oldest`, `_qualified`, `_settle`, `_later_in_range`, `_select`, `for_block`, `_nothing_carried` (journal seulement, commit `bedef8a4`) |
| `planned_gold_settlement.py` | la publication d'un Gold suivant (`elif followup`) |

Commits `285c06ac`, `280f266b` (test seulement) et `848c676b`, point 4 :

| Fichier | Fonctions |
|---|---|
| Core, `pgn/gold_chain_rules.h` | `ticket_rosettes_from`, `TicketRosettesFrom551f12d3`, `TicketRosettesActive` |
| Core, `pgn/gold_rosette_report.h` (nouveau) | `RosetteReportsAt`, `RosetteClaimInReport`, `RosetteReport`, `ReadCertifiedGap` |
| Core, `pgn/native_gold_rosette_claims.h` | `VerifyNativeGoldRosetteClaims` |
| Core, `pgn/native_early_gold_accepted_history.h` | `TicketRosetteFact`, `AppendRosetteAuditSources` |
| Core, `pgn/candidate_block_science.cpp` | les deux appels à `AppendRosetteAuditSources` |
| Core, `rpc/pgn_leaderboard.inc` | `ObserveLeaderboardGoldRecords` ; `ReadLeaderboardGap` devient `ReadCertifiedGap` |
| `src/engine/gold/gold_chain_rules.py` | `ticket_rosettes_from`, `ticket_rosettes_active`, `TICKET_ROSETTES_FROM_551F12D3` |
| `src/engine/gold/compact_audit_worker.py` | `_tickets_without_gold`, `_late_ack`, `_late_rosettes`, `_stage_rosettes`, `_offer_rosettes`, `_offer_due_rosettes`, `_open_audit_reports` |
| `src/engine/gold/relay_open_audits.py` | `miner_work` |
| `src/engine/runtime_host/horizon_range_awards.py` | `rosette_proofs`, `in_report`, `read_reports`, `read_awards` |

Tests : `tests/test_rosettes_robert.py`, `tests/test_ticket_rosettes.py`, `tests/test_autonomous_audits.py` et
`pgn/gold_self_reservation_test.cpp`.

## Revenir en arrière

Pour tout annuler, du plus récent au plus ancien :

```
git revert --no-edit bedef8a4 848c676b 280f266b 285c06ac 0927b409
```

N'annulez pas les commits de fusion `788aaa5a`, `6cd329d7` et `6574d92d` : ils apportent le lot correctif, pas les
rosettes. La branche est fusionnée avec le lot `66007aa1` par `6574d92d`.

Essai fait le 17 décembre sur une copie de `6574d92d`, sans le commit `bedef8a4` ajouté le 18 : aucun conflit, et le code obtenu est identique à celui du lot
`66007aa1`. Seule cette note reste ; `git revert` de son propre commit la retire aussi.

Deux retours partiels passent aussi sans conflit. Ils n'ont été ni compilés ni testés :

- `git revert --no-edit 848c676b 280f266b 285c06ac` retire le point 4 et garde les points 1 à 3 ;
- `git revert --no-edit bedef8a4 0927b409` retire les points 1 à 3 et garde le point 4.

## Attention : le moment compte

- **Tant que la hauteur vaut 0, ou n'est pas atteinte**, le retour est libre. Le Core ne change rien à ce que la chaîne
  accepte. Après le `git revert`, il faut recompiler le Core et le moteur.
- **Dès qu'un bloc porte la rosette d'un ticket sans Gold**, annuler le point 4 du Core ne suffit plus. Un Core sans la
  règle refuse ce bloc et se sépare de la chaîne. Il faudrait alors une nouvelle version du Core qui arrête la règle à
  une hauteur de fin, installée partout avant cette hauteur (ce n'est pas codé), ou une remise à zéro de la chaîne.
- Les points 1 à 3 peuvent être annulés à tout moment : ils ne changent que le moteur.

Avant d'activer la règle, la hauteur se fixe à deux endroits, avec la même valeur : `TicketRosettesFrom551f12d3` dans le
Core et `TICKET_ROSETTES_FROM_551F12D3` dans le moteur. Tous les nœuds doivent avoir ce Core avant cette hauteur.
