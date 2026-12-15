# Audit AC — composant ENGINE (src/engine), code de claude/beta65 (5fdc4e9)

## Résumé (pour un non-développeur)

1. Le moteur fonctionne et la plupart des tests passent, mais il n'a pas encore l'air écrit « d'un seul jet par une personne soigneuse ».
2. Deux problèmes à corriger d'abord : une astuce illisible dans la boucle de minage, qui peut laisser la carte graphique attendre jusqu'à 20 s avant chaque ticket, et deux tests de sécurité cassés que plus personne ne lance.
3. Un ancien protocole d'audit, celui de la « genèse », est encore présent (environ 2 000 lignes), alors que la passerelle actuelle refuse toujours ses requêtes : c'est du code mort.
4. Le relais d'audit garde deux copies presque identiques de sa fonction principale, avec des règles d'éligibilité qui ne sont déjà plus les mêmes.
5. L'expérience de tirage du 7 décembre (tirage_mode.py) est en français au milieu d'un code en anglais, sans test, et elle écrit un journal pendant le verrou de la base.
6. Le moteur repère une panne de mémoire GPU en comparant un numéro de ligne du code CUDA (« line1178 ») : la moindre modification de ce fichier casse cette détection.
7. Les fichiers principaux n'ont presque pas de commentaires (light_work_client : 12 commentaires pour 1 656 lignes), et certaines fonctions dépassent 300 lignes.
8. Le service CPU est écrit en style compressé (lignes de 40 instructions, noms d'une lettre).
9. Il reste aussi des fonctions et des en-têtes jamais appelés, des imports inutiles, des copies de constantes et des mentions de versions (« first beta », « legacy », « _v2 »).
10. Résultat : 2 BLOQUANT, 13 IMPORTANT, 16 MINEUR. Rien n'a été modifié dans le code.

## Scope and method

- Scope: every file under `src/engine/` (gold, runtime_host, cpu_auditor, prime_gap_native, shared_composite, proof, vanity, local_runtime_client.h) and the tests that exercise them. Scout, Gapcoin and Riecoin sources were not read.
- Read line by line: `gold/compact_audit_relay.py` (whole file), `gold/light_ticket_cycle.py` 1-890, `gold/compact_audit_worker.py` 1-520 and 828-870, `gold/light_work_client.py` 1-900, `gold/gold_gateway_server.py` 1-440, `gold/light_gateway.py` 1-250, `gold/epoch_issuance.py` 170-360, `gold/planned_work_gateway.py` 1-120 and 1060-1197, `gold/desktop_light_worker.py` 167-589, `gold/tirage_mode.py`, `gold/open_ticket_assignments.py` 560-620, `runtime_host/horizon_cpu_cycle.py`, `runtime_host/horizon_engine_host.py` 1-130 and 425-440, `cpu_auditor/shared_service/service.py` 1-120, plus 12 small files listed under "Clean files".
- Whole-tree checks (scripts kept outside the repository): AST scan of all 196 engine Python files for unused imports, definitions nobody references (whole repository searched, `wallet/` excluded), identical function bodies, functions over 150 lines, missing docstrings, version-like names, and `except ...: pass`. Comment and semicolon density for each file. A search for every `.h/.cuh/.hpp` under `src/engine` that no file includes. A check that every engine module has a production user and a test.
- Tests run with CPython 3.11.15:
  - Pass: test_unreported_ticket_hour (23), test_report_hour_is_absolute (4), test_publication_turn_recovery (42), test_light_miner_keeps_going (13), test_gold_survives_expiry (11), test_gold_social_profile_fallback (4), test_audit_batch (34), test_ticket_archive (17), test_runtime_peer_relay (7), test_wallet_epoch_migration (7), test_work_rates (7), test_network_cpu_source (5), test_active_audit_discovery (23), test_shared_audit_reveals (4), test_audit_reveal_batch (9), test_network_audit_publication (8), test_gold_publication_retry (5), test_windows_process_lease (2), test_network_audit_lifecycle (PASS), and the 4 test files inside `cpu_auditor/shared_service/` (28).
  - Fail: test_compact_gold_publication_recovery (5 errors) and test_compact_ticket_flow (3 errors). See B2.
  - Not run: test_runtime_preflight, which needs the `tuf` package (updater, outside this scope).
- Labels: **LU** means read and checked in the code, or reproduced by running it. **SUPPOSÉ** means inferred and not proven end to end.
- Wire schema tags such as `PGN_LIGHT_COMPACT_AUDIT_V1` are protocol identifiers that peers check. They are not "version numbers in names" and are not reported.

---

## BLOQUANT

### B1. The mining loop reads private variables of another class through closure introspection, then busy-waits up to 20 s
- **Where:** `src/engine/gold/light_ticket_cycle.py:478-506`, which works together with `src/engine/gold/compact_audit_worker.py:456-464`.
- **What:** `run_prepared_audits` re-imports `monotonic` and `sleep` inside the function, although both are imported at the top of the module. It then rebuilds `audit_handoff`, which is already in scope as a parameter of `stream_planned`, from `prefetch_audits.__code__.co_freevars` and `__closure__`. Next it reads and writes the private `__dict__` keys `_audit_asked`, `_audit_wanted` and `_audit_empty_looks` of `CompactAuditHandoff`, which reads them back through `vars(self)`. Finally it polls with `sleep(0.05)` for up to 20 s, on the thread that starts the next GPU ticket.
- **Why it matters:** readability and risk, plus a performance cost. Two classes share an undeclared contract made of string keys, and the closure trick breaks silently if a variable is renamed. The GPU can sit idle for up to 20 s before each ticket while slow relays answer, at most once every 5 s.
- **Fix:** give `CompactAuditHandoff` an explicit `request_immediate_lookup()` method that returns a `threading.Event`, with its counters set in `__init__`. Call it on `audit_handoff` directly and wait on the event with a short timeout. Remove the introspection and the local imports.
- **LU**

### B2. Two tests of the publication and recovery paths fail on today's code, and CMake runs neither
- **Where:** `tests/test_compact_gold_publication_recovery.py` (5 errors) and `tests/test_compact_ticket_flow.py` (3 errors).
- **What:** both tests build objects with `Class.__new__` and set attributes by hand. Since recent changes, `LightTicketCycle` needs `_completed_computations` and `_report_state_lock` (`light_ticket_cycle.py:110-115`, read by `compact_audit_worker.py:73`), and `MiningFlow` needs `reassignments` (`horizon_mining_flow.py:1501`). As a result, every test that reaches those lines fails with `AttributeError`. Neither file appears in `CMakeLists.txt`.
- **Why it matters:** missing tests. The two-writer race check and the "superseded audit" recovery check are the safety net for the files other sessions are editing right now, and that net is currently off without anyone being told.
- **Fix:** build the fixtures through the real constructors, or through a small factory next to the class. Register both files in `CMakeLists.txt`.
- **LU** (reproduced)

---

## IMPORTANT

### I1. The relay's `take` exists twice: `_take_legacy` and `_take_paired`, with diverging rules
- **Where:** `src/engine/gold/compact_audit_relay.py:384-571` and `:573-873`.
- **What:** about 150 lines are copied: payload validation, parsing of local slots, the four-branch `eligible` SQL, and `may_recheck`, whose body is identical at 496 and 707. The rules have already drifted apart. The paired path checks `_native_early_eligible` for early jobs and the legacy path does not. The replacement check depends on `not native_owned_only` in one path and on `not early` in the other.
- **Why it matters:** duplication with a correctness risk, because eligibility rules affect who may audit what. The production gateway always advertises `compact_audit_paired_batches`, and the client always sends `limit` and `worker`, so the legacy path is reached only by unpaired or non-batch calls (SUPPOSÉ: no current client sends those).
- **Fix:** move validation, local-slot parsing and the eligibility query into shared helpers. Then delete `_take_legacy`, or reduce it to a thin wrapper.
- **LU** for the duplication, **SUPPOSÉ** for the claim that the legacy path is unused.

### I2. Audit requests are routed through a shared, unlocked client attribute
- **Where:** `src/engine/gold/compact_audit_worker.py:413,421` sets and clears `client._pending_audit_gateway`. `light_work_client.py:779-830` reads and sets it (`compact_audit_take_target`, `compact_audit_retry_head`, `exchange_compact_audit`, `confirm_compact_audit_take`).
- **What:** the gateway chosen for the next audit `take` is stored on the single `LightWorkClient` instance. That instance is shared by the ticket thread, the audit prefetch executor and the reply sender. A `finally` block in one thread can clear the value another thread has just set.
- **Why it matters:** risk. An allocation could be sent to the wrong relay, or rejected with "issuing audit gateway changed", while the relays keep independent lease databases.
- **Fix:** pass the target gateway as an explicit argument to `_take_many` and `exchange_compact_audit`, or keep it in a per-call object. Do not use client-wide state.
- **SUPPOSÉ** (race inferred from the shared executors, not reproduced)

### I3. The whole "genesis audit" protocol cannot be reached from the production gateway
- **Server side (LU):** `PlannedWorkGateway` is built in exactly one place, `gold_gateway_server.py:893`, with `archive_free_gold=True` and no `initial_plan`. `self.audit_queue` is therefore always `None` (`planned_work_gateway.py:60-61`). That makes the following code unreachable:
  - the class `GenesisAuditQueue`, `genesis_audit_queue.py:49-628`, never instantiated;
  - the routes `planned_audit_ticket`, `planned_audit_nonce`, `planned_audit_state`, `planned_owner_opening` and `planned_owner_gold` (`planned_work_gateway.py:385-440`), which always answer `InvalidScope`;
  - the branch of `planned_report` that is not archive-free (`:1127-1153`);
  - `prepare_report_batch` (`:1155-1197`).
- **Client side (SUPPOSÉ dead, since only an operator profile can still select it):**
  - `light_audit_cycle.py` (401 lines) and `light_audit_handoff.py` (126);
  - `light_work_client.py:552-662`;
  - `light_ticket_cycle.release_genesis`, `publish_genesis` and `run_genesis_releases` (`:618-690`, `:1280`);
  - `desktop_light_worker.py:443-477` and `:509-554`;
  - most of `gold_audit_dialogue.py`.
- **Why it matters:** dead code, roughly 2,000 lines that a reader must understand for nothing.
- **Fix:** keep `exact_audit_states` and `settled_audit_requests`, which are still used, in a small module. Delete the rest together with the profile `kind`s that select it.

### I4. Functions and constants that nothing references (whole repository searched)
- **Where (all LU):**
  - `gold/gold_gateway_server.py:313` `acknowledge_owned_report` (64 lines);
  - `gold/early_gold_challenges.py:267` `ChallengeStore.open_replica`;
  - `runtime_host/horizon_cpu_cycle.py:22` `CpuCycleClient` (60 lines, superseded by `GuiCpuClient` in `horizon_cpu_bridge.py:54`);
  - `runtime_host/pgn_index.py:417,431,461,496,506,576` (`policy_rows`, `policy_count`, `policy_recent`, `iter_rows`, `count_rows`, `bin_counts`);
  - `runtime_host/pgn_native_contract.py:156,171,187,380` (`config_fields`, `reset_new_args`, `resume_args`, `rebase_pin`);
  - `runtime_host/pgn_plan.py:59` `query_endpoints`;
  - `runtime_host/pgn_prime_proof.py:90` `is_prime`;
  - `runtime_host/pgn_statistics.py:6,43` (`statistics_rows`, `saved_range_preview`);
  - `runtime_host/pgn_threshold_policy.py:247` `safe_view`;
  - `runtime_host/pgn_session.py:905` `assert_no_live_instance`;
  - `runtime_host/horizon_complement_feed.py:56` `primary_factor_cutoff_required`;
  - `gold/light_gateway.py:11` `SUPPORTED_CORE_READS`;
  - `cpu_auditor/shared_service/contracts.py:6` `WORKER_SHA`.
- **Note:** `owned_compact_audit_take` and `owned_compact_audit_reply` look unused, but `loopback_http.py:240` reaches them with `getattr(gateway, "owned_" + name)`. That string-built dispatch should become an explicit table so a reader can find the callers.
- **Fix:** delete them, and replace the `"owned_" +` dispatch with a named route table.

### I5. The 7 December draw experiment sits in the issuer's hot path, in French, with no test
- **Where:** `src/engine/gold/tirage_mode.py` (whole file), `epoch_issuance.py:14,221-238,352-353`, `native_active_work.py:15,132`.
- **What:**
  - The identifiers are French (`choisir`, `noter`, `candidats`, `plages`, `mineur`, `FICHIER`) in a code base that is otherwise English.
  - `work-draw.json` is read from disk on every draw.
  - `noter` appends to `work-draw.log` inside the `BEGIN IMMEDIATE` transaction of `_reserve`. The log line is written before the commit, so a failed commit still leaves a line behind.
  - `noter` swallows every exception (`except Exception: pass`, line 51).
  - The log grows without bound.
  - The module docstring refers to `mesures.py`, which is not in the repository.
  - No test covers the three modes.
- **Why it matters:** naming and consistency, risk (extra I/O while the database lock is held), and missing tests.
- **Fix:** once the experiment ends, either delete it or turn it into an English, documented `draw_policy` read once per epoch. Write the measurement line after the commit, rotate the log, and add a test for each mode.
- **LU**

### I6. A hidden environment escape hatch permanently retires client rounds
- **Where:** `src/engine/gold/epoch_issuance.py:313-318`.
- **What:** when no range is eligible and the variables `PGN_WORK_DRAINED_ISSUER` and `PGN_WORK_DRAINED_HEAD` match, the issuer inserts a permanent row in `work_retired_client_rounds`. The `environ` import is done locally. The variables are documented nowhere and tested nowhere.
- **Why it matters:** risk. An operator-only behaviour that writes persistent state is invisible to a reader, and a forgotten variable keeps acting.
- **Fix:** turn it into an explicit, documented issuer option passed at construction, and add a test.
- **LU**

### I7. Compressed "golfed" style in several engine files
- **Where:**
  - `cpu_auditor/shared_service/service.py` (387 lines, 201 semicolons, one-space indentation; line 77 alone sets about 40 attributes; names such as `cp`, `inv`, `v`, `r`, `c`, `a`, `b`);
  - `runtime_metrics.py`, `native_transport.py` and the four `test_*.py` files beside them;
  - `runtime_host/horizon_cpu_source.py`, `horizon_peer_relay.py`, `horizon_report_reconciliation.py`, `horizon_local_runtime.py`, `horizon_hardware_probe.py`, `horizon_cpu_bridge.py`;
  - `horizon_sync_guard.py`, which mixes one-space and four-space indentation in the same file.
- **Why it matters:** readability. These files contradict the "one careful human" standard outright.
- **Fix:** reformat to PEP 8 with one statement per line and full names. This is a mechanical change with no behaviour change, and these files have tests to confirm it.
- **LU** (measured)

### I8. The core Gold files have almost no comments or docstrings
- **Where (measured, comment lines / total lines):** `light_work_client.py` 12/1656, `light_gateway.py` 1/744, `gold_gateway_server.py` 13/924, `planned_work_gateway.py` 14/1197, `light_audit_cycle.py` 2/401, `pgn_native_contract.py` 0/412, `horizon_gold_candidates.py` 0/230, `active_frontier.py` 0/161. Across the engine, 327 functions longer than 25 lines have no docstring.
- **Why it matters:** readability. The protocol rules (who may audit, when a lease moves, which clock applies) exist only as code.
- **Fix:** give each public method a one-line docstring that states the rule it enforces. Comment every `if` that encodes a protocol decision.
- **LU** (measured)

### I9. Functions too long to review
- **Where:** `desktop_light_worker.main` 419 lines, with nine profile kinds in one `if/elif`; `compact_audit_relay._take_paired` 301 lines, with six nested closures; `light_ticket_cycle.stream_planned` 295 lines, with ten nested closures; `horizon_engine_host._run` 222; `horizon_network_audits.process_one` 212; `horizon_assigned_audit_recovery.claim` 194; `planned_gold_settlement.submit` 193; `planned_work_gateway.planned_work` 188; `epoch_issuance._reserve` 177; `pgn_detached_worker.boot_main` 179; `pgn_owner_recovery.recover` 167; `gold_gateway_server.main` 168.
- **Why it matters:** readability and testability. Nested closures cannot be tested one by one.
- **Fix:** split along the existing comments, for example one function per profile kind and per round phase.
- **LU**

### I10. Core errors are recognised by their exact English message and by argument position
- **Where:** `src/engine/gold/light_gateway.py:208-229` and `gold/compact_receipt_queue.py:28-33`.
- **What:** strings such as `"Actor or round is absent from the anchored plan"` are compared together with `args[10]` and `args[13]`. A bare `except Exception` turns any programming error (`TypeError`, `KeyError`) into `CoreObservationError`, and `from None` discards the cause.
- **Why it matters:** risk. Rewording a Core message silently changes a miner-visible outcome, and real bugs end up hidden as "Core read failed".
- **Fix:** match on Core error codes, or on a stable reason field added on the Core side. Catch `CoreRpcError` and `CoreRpcUnavailable` only, and keep the cause in the log.
- **LU**

### I11. GPU out-of-memory detection depends on a line number in the CUDA source
- **Where:** `src/engine/runtime_host/horizon_engine_host.py:130` compares the output with `b"PGN CUDA out of memory line1178"`. In `search_worker.cu:31-37`, `CHECK` prints `__LINE__`, and line 1178 is `cudaMalloc(&buffers.bitmaps, ...)`.
- **Why it matters:** risk. Any edit above line 1178 of `search_worker.cu` turns the recoverable bitmap OOM into an ordinary worker failure, and nothing reports it.
- **Fix:** have the worker print a stable tag for this allocation, such as `PGN CUDA bitmap allocation failed`, and match on that tag.
- **LU**

### I12. The relay's audit scheduler has no test
- **Where:** `CompactAuditRelay.take`, `_take_paired`, `_take_legacy` and `_claim_in_transaction` (`compact_audit_relay.py:379-927`). A repository search finds no test that calls `take` or sends `paired`.
- **Why it matters:** missing test for the most complex logic in the engine: paired grants, redraws, worker binding and the local versus remote choice.
- **Fix:** add focused tests on a temporary SQLite database with a fake gateway. Cover a paired grant, a worker retry that returns the same lease, a redraw after expiry, and the local reservation that excludes remote grants.
- **LU**

### I13. Most Gold modules have no direct test
- **Where:** 31 of the 47 modules in `src/engine/gold` are not even named in any file under `tests/`. Among them: `loopback_http` (HTTP request parsing), `gold_work_identity` and `native_work_transport` (peer identity and transport), `audit_payments`, `gold_plan_approvals`, `late_audit_challenge`, `ticket_intent`, `gold_publication`, `light_wallet_worker` and `tirage_mode`.
- **Also uncovered:** the DER/TLS pin parser (`certificate_key_pin`/`_der_element` in `light_work_client.py:144-175`) has no test, and neither do the draw modes of `epoch_issuance`.
- **Why it matters:** missing tests for parsers that face the network.
- **Fix:** add small unit tests, starting with the TLS pin parser, the HTTP request parser and the issuance draw.
- **LU**

---

## MINEUR

### M1. Native headers that nothing includes, one of them an exact copy
- **Where:** `prime_gap_native/composite_device_pages.h`, `frozen_canonical_table.h`, `gpu_owner_buckets.cuh`, `production_cohort_plan.h`, `gpu_small_factor_page.cuh`, `shared_composite/gpu_small_factor_page.cuh`, and `cpu_auditor/cpu_inventory.h`. They are listed only in `SCIENTIFIC-SOURCE-INPUTS.json`.
- **What:** `shared_composite/gpu_small_factor_page.cuh` is byte-identical to the `prime_gap_native` copy (135 lines), while the other `shared_composite` headers are two-line forwarders.
- **Fix:** turn the copy into a forwarder or delete it, and decide whether the other unused headers are provenance or dead code.
- **LU**

### M2. Unused imports (46 found)
- **Examples:** `Path` in 9 runtime_host modules; `open_ticket_assignments.py:22,26` (`TicketAssignmentRejected`, `TicketPlanInactive`, `scoped_audit_challenge`); `planned_work_gateway.py:12` `AUDIT_LEASE_SECONDS`; `early_gold_challenges.py:17` `_script`; `horizon_engine_host.py:36` `NATIVE_SOURCE`, `IMAGES`; `pgn_session.py:9,11` `struct`, `shutil`; `pgn_owned.py:15` `sys`; `horizon_network_worker.py:12` `math`; `service.py:2` `hashlib`; `native_transport.py:2` `queue`; `horizon_complement_runtime.py:10` `SOURCE_SHA`, `QUALIFIED_VARIANTS`.
- **Not unused:** `pgn_retention_rule.py` is a deliberate re-export module.
- **Fix:** remove them.
- **LU**

### M3. An import at the bottom of a file to work around a circular import
- **Where:** `horizon_cpu_cycle.py:231` (`from horizon_cpu_source import CpuOnlyNormalSource`).
- **What:** only `tests/test_cpu_normal_contracts.py` imports this name from here, and `horizon_cpu_source.py:64` in turn imports `cycle_request` lazily.
- **Fix:** move `cycle_request` into a small shared module and import normally.
- **LU**

### M4. Version history in comments and names
- **Comments:** `compact_audit_relay.py:305` ("legacy expiry"), `:475` ("the first beta's queue order"), `compact_audit_worker.py:292` ("Restore the first beta's remote-first acquisition"), `:1054` ("legacy gateway"), `light_work_client.py:1` ("Horizon v1"), `light_ticket_cycle.py:54` and `planned_work_gateway.py:272` ("an older issuer").
- **Names:** `_take_legacy`, `_legacy_gold_candidates` (`light_ticket_cycle.py:889`), `_transport_v2` (`pgn_owner_recovery.py:23`), and `membership["legacy_root"]` used as the rosette root (`light_ticket_cycle.py:737,866`).
- **Fix:** describe what the code does now, and rename `legacy_root` to `rosette_root`.
- **LU**

### M5. Misleading or inconsistent names
- `AUDIT_SLOTS_PER_TICKET = 3` (`compact_audit_dialogue.py:8`), although a ticket has slots 0 and 1. The value is really a batch limit.
- `self._files` holds a `Lock` (`compact_audit_worker.py:73`).
- `SCRIPT` accepts any script in `light_gateway.py:18` but only P2WPKH in `light_wallet_worker.py:16`.
- French identifiers in `tirage_mode.py` (see I5).
- **Fix:** rename to `MAX_AUDITS_PER_TAKE`, `_report_state_lock`, `ANY_SCRIPT`/`P2WPKH_SCRIPT`.
- **LU**

### M6. "Private" helpers used as a public API
- `_hash`, `_wire`, `_uint` and `_validate_signature` from `light_gateway` are imported by more than 10 modules, and `_id` and `_script` from `ticket_intent` the same way.
- Objects also reach into each other's private members: `cycle._report_state_lock`, `cycle._retained_report`, `client._gateways`, `LightWorkClient._verify_compact_report_path`, `LateAuditChallenge._distinct_operators`, `challenge._operator_at`, `pgn_output_spool._encoded` and `_binding_name`.
- **Fix:** give them public names in one small validation module.
- **LU**

### M7. Duplicated constants and parsers that have drifted apart
- **Regex constants:** the same patterns are redefined under different names (`HASH`/`SHA256_HEX`, `DECIMAL` twice, `SCRIPT`/`AUDIT_SCRIPT`) in `light_gateway.py`, `light_work_client.py`, `ticket_intent.py`, `horizon_audit_snapshot.py` and `horizon_queue_anchor.py`.
- **Plan roster parsing:** parsed twice in `compact_audit_relay.py`. At `222-229` it has a size check and the `Reader` inside `try`. At `965-972` it has no size check, and `plan["plan"]` and `canonical_hex` sit outside `try`, so a malformed Core reply raises `KeyError`/`ValueError` instead of `CoreObservationError`.
- **Push-data decoding:** copied in `horizon_gold_publications.py:51-53` (`.get(op, 0)`) and `horizon_range_awards.py:99-101` (`[op]`, which raises `KeyError` for an opcode above 78; SUPPOSÉ that this escapes the caller).
- **Window width:** `epoch.width != 100` in `open_ticket_assignments.py:601` repeats `active_frontier.WIDTH`.
- **Fix:** one shared validation module and one shared reader.
- **LU**

### M8. Attributes created on the fly instead of in `__init__`
- **Where:** `compact_audit_worker.py:389` (`self.__dict__.get("_audit_gateway_turn", 0)`), `:456`; `light_work_client.py:1197,1290` (`vars(self).setdefault("_stuck_work_routes", {})`); `gold_gateway_server.py:415`; `horizon_engine_host.py:435`; `pgn_owned.py:350`.
- **Why it matters:** this pattern is also what made B2 possible.
- **Fix:** initialize these attributes in `__init__`.
- **LU**

### M9. `functools.lru_cache` on instance methods
- **Where:** `gold_gateway_server.py:423,462`; `open_ticket_assignments.py:590,598`; `early_gold_challenges.py:39,72,76`; `planned_work_gateway.py:657`; `native_active_work.py:43`; `compact_gold_batches.py:496`.
- **Why it matters:** the cache keeps `self` alive and is shared by every instance.
- **Fix:** use a per-instance cache dictionary, or `cached_property` keyed by head.
- **LU**

### M10. Schema creation inside the hot transaction
- **Where:** `epoch_issuance.py:187` runs `CREATE TABLE IF NOT EXISTS work_retired_client_rounds` in every `_reserve` transaction, and `planned_work_gateway.py:1139` does the same per report.
- **Fix:** create the tables once, at construction.
- **LU**

### M11. A single ticket-deadline slot while computations can run concurrently
- **Where:** `light_ticket_cycle.py:167-171` stores `self.ticket_hour_ends`.
- **What:** `compute_planned` can run concurrently, as the two-writer test does, so two calls overwrite each other's value.
- **Fix:** pass the deadline to `run_job` as an argument.
- **SUPPOSÉ**

### M12. A startup migration of an old private installation runs on every start
- **Where:** `compact_audit_relay.py:77-98`.
- **What:** each start runs `DROP TRIGGER`, a column check, and the shortening of old 24 h leases (`PREVIOUS_AUDIT_LEASE_SECONDS`). The chain was rebuilt today, so this migration probably has nothing left to migrate.
- **Coupling:** the relay also reads the `challenges` table owned by `early_gold_challenges` through SQL embedded in a class attribute (`AUDIT_WINDOW`, `:931`).
- **Fix:** remove the migration after confirming that no old database remains, and expose the audit window through the challenge store's API.
- **SUPPOSÉ**

### M13. The engine host version is maintained by hand
- **Where:** `horizon_engine_host.py:38` sets `ENGINE_HOST_VERSION = "2026.11.24.114"`.
- **What:** `tools/component_versions.json` declares `"gpu": "2026.11.24.114"`, and `tests/test_engine_host_builder.py` enforces that the builder receipt matches it. The obsolete `tools/build_audit_batch233_host.py` still pins an older qualification cohort.
- **Fix:** keep the declaration and `ENGINE_HOST_VERSION` aligned whenever the engine changes.
- **SUPPOSÉ** (that this build path is obsolete)

### M14. The PGN worker reports a Scout version number
- **Where:** `search_worker.cu:624-625` defines `PGN_RELEASE_VERSION` from `SCOUT_VERSION "1.3.5"` (`scout_version.h`).
- **Fix:** name the PGN engine version on its own terms.
- **LU**

### M15. Tests that CMake never runs
- 73 of the 184 `tests/test_*.py` files are not registered in `CMakeLists.txt`, 18 of them engine tests; all of these pass by hand except the two in B2.
- `src/engine/cpu_auditor/shared_service/` holds 4 test files inside the product tree, and only `test_control_lease.py` is registered.
- **Fix:** register them, and move the in-tree tests to `tests/`.
- **LU**

### M16. Small sloppiness
- Missing spaces in messages and comments: "exceeds32KiB" (`service.py:40,99,105,338`, `horizon_cpu_cycle.py:34,53,156`) and "At most10changed … a1Hz" (`horizon_progress_cadence.py:31-33`).
- Wrong continuation indent at `light_ticket_cycle.py:290`.
- `except Exception: pass` at `horizon_archive_lane.py:79` and `horizon_cpu_cycle.py:197`.
- `gold_work_identity.probe_native_work_peer` catches only `HTTPException`, so `ValueError` from JSON parsing and `OSError` propagate.
- **LU**

---

## Clean files (read in full, nothing to report)
`gold/native_ticket_job.py`, `gold/ticket_window_route.py`, `runtime_host/pgn_paths.py`, `runtime_host/horizon_compute_lease.py`, `gold/gold_work_identity.py` (except M16), `runtime_host/horizon_progress_cadence.py` (except the typography in M16), `cpu_auditor/shared_service/test_control_lease.py` (except the style in I7).

## Not read line by line (whole-tree scans only)
The scans above covered all of `src/engine`, but these large files were only spot-checked: `runtime_host/horizon_mining_flow.py`, `horizon_network_audits.py`, `horizon_network_worker.py`, `pgn_session.py`, `pgn_output_spool.py`, `horizon_audit_batch*.py`, `gold/planned_gold_settlement.py`, `compact_gold_batches.py`, `early_gold_challenges.py`, `lease_epoch.py`, and the CUDA kernels in `prime_gap_native/*.cuh`. A second pass on them would probably find more items of the I8/I9 kind.
