# M19 — Production de blocs après expiration

**Verdict du banc local — REFUS.** Conserver b131 en l'état. M17 corrige le blocage observé à H440. Un autre scénario bloque encore tous les Gold du mineur tant que la tête reste au même bloc. Il suffit qu'un membre du lot expire entre sa signature et sa remise. On observe alors trois envois du même lot refusé, y compris au moment de publier le Gold d'un autre ticket.

## Vérification séparée des versions

| Sources du moteur | Cycle H440 | Contrôle de production |
|---|---|---|
| b132, `bd32152` | Échec avant le premier bloc, sortie 1 | Témoin négatif du cycle seul |
| `bd32152` avec le seul changement de M17 | Réussite, sortie 0 | 131 réussites sur 144, 8 assertions en échec et 5 erreurs, sortie 1 |
| Worktree `d0a20f3`, M16 compris | Réussite | 131 réussites sur 144, 8 assertions en échec et 5 erreurs, sortie 1 |

Pour isoler M17, le banc a chargé les modules Python extraits de `bd32152` avec le seul `compact_audit_worker.py` de `d0a20f3`. Ce fichier était identique dans `bd32152` et dans le parent de M17. Les changements d'affichage de M16 sont donc exclus de cette comparaison. Les numéros de ligne ci-dessous sont ceux de `d0a20f3` dans `src/engine/gold`. Les échecs décrivent des scénarios simulés, parfois plusieurs observations du même défaut. Ils ne constituent pas treize incidents constatés sur le réseau.

### Ce que le cycle prouve

`tests/test_gold_production_cycle.py`, classe `ProductionCycle`, méthode `test_expired_reports_then_gold_child_and_two_audits`. Le scénario conserve la même base SQLite en mémoire côté passerelle et le même répertoire temporaire côté mineur. À l'échéance signée de deux réservations, la passerelle archive les deux rapports sans inclusion. Le mineur garde les deux fichiers. Il réserve la plage 1478, prépare le rapport et signe la publication. Dans b132, `prepare_batch` tente de redéposer une ancienne réservation. La réponse est `This reservation expired or its range was included`. La préparation s'arrête avant l'envoi du Gold. M17 vérifie l'inclusion puis écarte uniquement ce redépôt à échéance (`compact_audit_worker.py:398–435`).

Le test exige l'inclusion à 441, aucune ouverture avant la balise, un autre Gold à 442, le tirage de deux auditeurs distincts, aucun reçu avec un seul auditeur, puis un reçu unique. Le Core simulé l'inscrit à 443 et la passerelle doit retrouver son règlement. Les hauteurs servent à rejouer le scénario. Les blocs 441 à 443 du test ne sont pas ceux du réseau. Les écarts, résultats GPU, signatures, preuves natives, échanges réseau et décisions du Core sont simulés. Le test appelle les vraies fonctions du moteur pour réserver, sceller, déposer, constituer le lot, publier, ouvrir, répondre et récupérer le reçu. Il ne valide ni le calcul GPU ni le consensus.

## Relecture des changements depuis 62031cb

Les références **C** et **H** correspondent aux classes `ProductionCycle` et `ProductionHistory` de `tests/test_gold_production_cycle.py` et `tests/test_production_reservation_history.py`. Chaque ligne renvoie à une méthode de test. Les treize cas suivants restent bloquants.

| Chemin et preuve | Conséquence observée | Test |
|---|---|---|
| `planned_gold_settlement.py:331–345,688`, `compact_gold_batches.py:537–548` | L'expiration d'un membre supprime le lot préparé entier. La soumission du gagnant encore valide échoue avec `Gold claim does not match the prepared report batch`. | H `test_expiry_between_quote_and_submission_keeps_prepared_winner` |
| `light_ticket_cycle.py:1356–1360,1485–1486,1520–1528` | L'intention signée du lot supprimé est réessayée avant chaque nouveau Gold tant que le parent reste le même. Trois tentatives, une seule paire requête et engagement, aucun bloc. | C `test_expired_member_cannot_pin_the_next_two_publications` |
| Même reprise et `planned_gold_settlement.py:347–353` | Une coupure au premier envoi puis l'expiration du gagnant lui-même bloquent également le gagnant suivant. | C `test_expired_winner_cannot_pin_a_later_gold` |
| `planned_gold_settlement.py:343–345,577`, `relay_gold.py:525–529` | Un pair avait vérifié le lot. Après expiration d'un membre, la nouvelle présentation du lot ne rétablit pas la vérification du Gold. Le résultat reste indéterminé. | H `test_peer_claim_still_reaches_core_after_another_member_expires` |
| `light_work_client.py:1383–1390`, `compact_audit_worker.py:317–345,1892–1895` | Un autre propriétaire a inclus la même plage sans règlement à ce stade. L'erreur de correspondance de l'ancienne copie remonte jusqu'à la préparation d'un Gold indépendant. | C `test_reassigned_included_before_settlement_cannot_veto_unrelated_gold` |
| `light_ticket_cycle.py:1066–1082,1373` | Après une interruption avant la préparation du lot, une nouvelle heure sur la même plage retrouve le catalogue immuable de l'ancienne requête. La nouvelle publication échoue avant le dépôt. | C `test_reissued_range_after_interrupted_batch_can_publish` |
| `planned_gold_settlement.py:362–371,473`, `relay_self_reservations.py:208–255` | La fenêtre de tirage se déplace. Hors fenêtre, une ancienne ligne non incluse conserve sa place alors que le Core admet encore la nouvelle réservation du pair. Le nouveau rapport est refusé. | H `test_expired_unplaced_hour_cannot_veto_admitted_peer_report` |
| `planned_gold_settlement.py:278–284`, `self_reservations.py:259–263,359–369` | Après une inclusion tardive puis une réorganisation, la plage sortie de la fenêtre reste marquée incluse dans l'archive. La réservation recevable est déclarée périmée. | H `test_orphaned_archive_cannot_veto_admitted_reservation` |
| Même archive, `planned_gold_settlement.py:488` | Le dépôt direct du nouveau rapport est également refusé. | H `test_orphaned_archive_cannot_veto_admitted_report` |
| `relay_self_reservations.py:116–124,191–206`, `self_reservations.py:359–369,513–520` | Sur l'ancien Core sans fenêtre certifiée, le filtre exclut les plages réglées mais n'autorise aucun archivage. Avec les 400 rapports expirés non inclus, le tirage ne donne rien. C'est une limite du choix conservateur de M14. | H `test_legacy_core_draw_with_only_expired_unplaced_reports` |
| `compact_audit_worker.py:418–435`, `light_ticket_cycle.py:965–981` | Si la nouvelle génération est écrite pendant que la réponse du dépôt précédent est en vol, l'accusé ancien remplace son état sur disque. Cet entrelacement est imposé dans le test. | C `test_delayed_stage_ack_cannot_overwrite_reissued_commitment` |
| `light_ticket_cycle.py:851–853,882–889`, `compact_audit_worker.py:57,954–962,1073–1084` | Une inclusion tardive concerne l'ancienne génération. La reprise ignore son archive `.expired-*` aux deux tours, alors que le tirage désigne précisément son engagement. L'audit reste en attente. | C `test_reissue_then_late_inclusion_rechecks_previous_generation_on_restart` |
| `desktop_light_worker.py:435`, `compact_audit_worker.py:509,514–525,1180–1187,1291` | Après règlement, le traitement des rosettes supprime le rapport détaillé même en l'absence de rosette à déposer. Si le règlement quitte la chaîne, l'ouverture au redémarrage échoue. Ce comportement préexistant compromet la reprise des archives. | C `test_archive_reopens_after_settlement_reorg_with_rosettes_enabled` |

### Témoins et limites de l'attribution

* Le même lot soumis avant E passe. Le même gagnant peut refaire son lot si E intervient avant la signature. Voir H `test_same_prepared_intent_before_expiry_control` et `test_same_winner_can_rebuild_before_quote_after_another_member_expires`.
* Avec une fenêtre certifiée, les 400 expirations libèrent le tirage. Un refus de dépôt pour une plage prise n'empêche pas de réserver la suivante. Voir H `test_certified_core_full_window_expiry_control` et `test_refused_deposit_does_not_hold_the_next_range`.
* Sans le traitement des rosettes, la réouverture réussit après réorganisation. Voir C `test_archive_reopens_after_settlement_reorg_without_rosettes_control`.
* Les contrôles de M11 et M14 couvrent aussi les indices anciens, l'identité de la réservation, le dépôt reçu après E, la lecture du registre sur un ancien Core, le redémarrage et la reprise de la plage 38. Voir `test_expired_self_reports.py`, `test_settled_draw.py` et `test_light_miner_door_client.py`. `relay_reports.py:212–219` refuse bien la vieille preuve. `light_work_client.py:405–411` protège la réservation locale contre un accusé ancien, indépendamment de la copie du rapport affectée ci-dessus.
* `test_compact_gold_expired_rebind.py` vérifie les refus au redépôt secondaire, le changement de tête et le refus du gagnant lui-même. `test_audit_cold.py`, `test_open_audit_rotation.py`, `test_opening_resume_priority.py`, `test_open_audit_recovery.py` et `test_relay_open_audits.py` couvrent des chemins de reprise, d'ouverture et de relais.
* Les autres changements relus portent sur la sortie de statut (`desktop_light_worker.py:88–93`), l'ordre d'enregistrement avant démarrage (`gold_gateway_server.py:735–742`), la conservation des places vérifiées et la rotation (`compact_gold_batches.py:300–339`, `relay_open_audits.py:815–902`), et la vue M16 (`planned_work_gateway.py:932–970`, `relay_open_audits.py:687–721`). La comparaison isolée permet d'écarter M16 comme condition nécessaire aux échecs. Aucun service réel n'a été lancé.

## Rejouer

Depuis `C:/PGN/atelier/banc-non-regression`, avec Git Bash et les dépendances du banc déjà installées, les chemins relatifs sont résolus depuis le dossier du lanceur.

```bash
bash lancer.sh ../qual-m14 --cycle-production
bash lancer.sh ../astra-banc --cycle-production
bash lancer.sh ../astra-banc --production
bash lancer.sh ../astra-banc
```

Le premier test doit échouer sur le témoin b132, le deuxième réussir sur M17. Le troisième commande le verdict M19. Le quatrième lance le banc habituel si ce contrôle passe. Le lanceur appelle `tests/production_gate.py` du banc contre le moteur désigné, même si ce moteur ne contient pas encore ces tests. Les erreurs, échecs, tests ignorés et échecs attendus interdisent le feu vert. L'option isolée sert au diagnostic du témoin.

**Priorité de correction.** Conserver la preuve exacte d'un lot signé pendant sa remise et réconcilier sa réception avant tout nouvel envoi. Si un refus définitif rend ce lot inutilisable, isoler son intention, reconstruire pour le gagnant encore admissible et laisser passer le ticket suivant. Garder les engagements et les calculs des générations distinctes tant qu'une inclusion ou une réorganisation peut les rendre nécessaires. Ne jamais prolonger E ni contourner la vérification du Core.
