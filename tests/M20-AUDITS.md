# M20 — Auditer après le départ du mineur

Base du banc `91ea989`. Reprise du moteur Python de M9 (`93073c9`, y compris ses dépendances M7/M8). Aucune hauteur activée, aucun changement de Core. Les numéros 441 à 443 ci-dessous sont ceux du simulateur M19.

## Consignes d’Alex, 15 décembre

> « Quand il y a un rapport, il y a 2 audits dedans. Quand un mineur attaque un ticket, le système prend 2 audits de préférence dans le même rapport et ensuite il prend un 3e audit de rattrapage dans un autre rapport. S'il y a déjà un rapport avec un audit sur 2 de fait, on va alors privilégier celui-là. »

> « n'importe qui est censé pouvoir le faire, moi compris. Ça ne doit jamais arriver ».

Source des citations : `regle-audits-alex.md`. Le moteur et les tests n'utilisent ni nom de machine ni estimation du nombre de mineurs connectés pour attribuer un droit.

## Les cinq rapports antérieurs

* **1209, 1384, 1404** — rechercher sur tous les pairs l'ouverture signée et les éventuels reçus déjà produits pour le même rapport, la même inclusion et la même balise. Avant M9, une racine sans les données d'ouverture ne suffit pas. Si l'ouverture manque partout, il faut retrouver l'état d'origine et la signature requise. Une activation ultérieure ne peut pas fabriquer ces pièces. Conserver le rapport et l'échéance signée. Voir `early_gold_count_proof.py:42–70`, `compact_audit_worker.py:1304`, `open_gold_audits.py:188–202` et le test de l'ouverture absente dans `test_m20_legacy.py`.
* **1353, 1387** — vérifier séparément que l'ouverture existe et que Core autorise cet auteur à la tête considérée. Un seul appareil visible ne suffit pas à établir ce droit. Le tirage historique se fonde sur les auteurs des blocs précédents. M9 conserve ce filtre. Voir `native_gold_open_audit.h:83–118`, `native_compact_gold_early_scope.h:118–138,179–182` et `native_compact_gold_kzg_carrier_preview.h:33–38`. Aucun des cinq dossiers réels n'a été lu ni modifié pendant M20.

## Chemin court et conditions de mise en service

1. **Moteur, sans changer les règles en vigueur.** Garder les ouvertures et les reçus historiques valides. Une machine de remplacement peut déjà répondre si elle dispose de l'ouverture et si Core l'autorise. La branche locale prépare aussi le futur format. `light_ticket_cycle.py:979` construit un dépôt signé de 100 points publics. `relay_reports.py:225,317–338`, `planned_gold_settlement.py:489–555` et `compact_gold_batches.py:518` vérifient, transmettent et relisent les dépôts après reprise SQLite. Le lot et son gagnant restent liés à la même racine, même après refus d'un reçu facultatif.
2. **Avant activation.** Raccorder le calcul natif des empreintes des centiles et la vérification Schnorr aux interfaces du moteur. `LightTicketCycle` reçoit `completed_centiles` et `autonomous_curve`. `CompactAuditHandoff` reçoit `AutonomousWorker(curve, compute_centile, interval)`. `PlannedGoldSettlement` et `OpenAuditService` doivent recevoir la courbe et le contrôle canonique d'admission du rapport à sa hauteur, le premier reçoit aussi le vérificateur de signature. Valider que les moteurs de recherche et d'audit fournissent les mêmes empreintes pour toutes les paires de nombres premiers, y compris à cheval sur deux centiles. Les comptes seuls ne suffisent pas. Mesurer la taille des blocs et la reprise de l'index depuis la hauteur d'activation. Le calcul Python de référence et la courbe des tests ne sont pas un accélérateur de production.
3. **Consensus, activation coordonnée sur une même hauteur future.** Reprendre et qualifier les vérificateurs C++ M9 pour les dépôts et reçus. Deux décisions distinctes dans `gold_chain_rules.py:67–74`, toutes deux à zéro sur les chaînes existantes.
   * `autonomous_audits_from` porte sur le bloc d'inclusion. Core doit imposer les dépôts complets à l'inclusion, vérifier leur lien au lot, publier le tirage après la balise et vérifier le reçu versionné. Conserver le format initial pour les rapports placés avant ce seuil.
   * `universal_auditors_from` porte sur le bloc qui contient le reçu, y compris celui d'une ouverture historique valide. Adapter la sélection et la validation C++ de M9. Core doit indiquer explicitement `universal=true` dans le tirage, confirmer `drawn` pour l'acteur présenté sur le chemin historique et accepter les deux réponses distinctes d'un même signataire. Toute réponse reste liée au rapport, à la balise et à son numéro d'audit. La règle locale seule ne suffit pas. Tester les deux limites de hauteur, la relecture historique, une réorganisation et les paiements hebdomadaires sur une copie avant activation. Les anciens Core ne savent pas valider ces nouveaux blocs.
4. **Après inclusion.** Chaque nœud peut reconstruire les tâches depuis les blocs. `autonomous_rounds.py:137–213` lit la branche, reprend au bloc suivant, la reconstruit en cas de divergence et retire les rapports réglés. Les réponses partielles sont locales et remplaçables. Un autre nœud peut repartir du seul bloc. `compact_audit_worker.py:1287` prend le travail au premier échange. `relay_open_audits.py:665` exige la vérification du reçu par Core. Une réponse seule ne règle rien. Le reçu complet circule via `ReceiptKind`. Une preuve montre la connaissance du résultat. Elle ne démontre ni l'indépendance des machines ni un nouveau calcul si quelqu'un dispose déjà des résultats privés. L'autorisation du propriétaire seul doit donc être assumée explicitement au niveau du consensus.

## Vérification hors réseau

Depuis `tests/` avec Python 3.11 et les dépendances du banc sur le chemin d'importation :

```text
python -B -m unittest test_autonomous_opening_proto test_autonomous_witness_proto test_autonomous_template test_autonomous_audits test_m20_legacy test_m20_deposit test_m20_autonomous test_m20_production test_relay_reports test_opening_place test_gold_before_stage test_open_audit_draw test_open_audit_handoff
```

**140 tests réussis.** `test_m20_production.py` utilise le cycle H440 de M19 avec deux rapports expirés, un nouveau Gold à 441, une balise simulée à 442, un nouveau worker sans dossier du propriétaire, deux réponses, un reçu et son règlement à 443. Il rejoue ce cycle avec le propriétaire seul, puis avec un tiers seul. Le Core, les identités et la sortie GPU y sont simulés. `test_m20_autonomous.py` recalcule les vrais centiles sur de petits intervalles et vérifie les signatures, le Gold et les membres du lot, la reprise, le changement de balise, le report d'une vérification et le refus des données incorrectes. `test_m20_deposit.py` emploie deux bases SQLite et le relais réel à transport simulé. `test_m20_legacy.py` vérifie les limites des anciens dossiers.

**Banc existant inchangé.** `bash ../banc-non-regression/lancer.sh ../astra-banc --cycle-production` réussit. La commande sans option s'arrête au contrôle M19 avec le code 1. Comparaison avec les sources extraites de `91ea989` sur les mêmes 144 tests : 131 réussites, les mêmes 8 échecs et 5 erreurs, aucun nom d'échec ajouté ni retiré. La suite suivante de `lancer.sh` n'est donc pas atteinte. Voir `M19-PRODUCTION.md`. Mise en production refusée.
