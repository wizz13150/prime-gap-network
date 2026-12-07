# Audit AC — INTERFACE component (PGN Horizon)

## Résumé (pour non-développeur)

1. L'interface fonctionne, mais une grande partie du code ne se lit pas comme écrit « d'un trait par une personne soigneuse » : le démarrage tient dans une seule fonction de 2 570 lignes, avec des lignes de plus de 1 000 caractères.
2. Plusieurs actions figent la fenêtre : au lancement après une mise à jour, Horizon vérifie jusqu'à 1 Go de fichiers avant de s'afficher ; dans l'onglet « adresse personnalisée », chaque frappe relit et vérifie un programme de plusieurs dizaines de Mo.
3. En mode Light Miner (sans portefeuille local), le bouton « Updates » revérifie tout le dossier Core sur le fil de l'interface.
4. Sous Ubuntu, si l'installateur de mise à jour plante sans laisser de résultat, la fenêtre « Software updates » reste bloquée et ne se ferme plus ; les vérifications automatiques s'arrêtent aussi.
5. Le programme livré contient encore l'adresse privée d'une machine de développement (Tailscale d'ALEX) et des données d'un ancien réseau de test.
6. Un « pilote de test » (clics simulés, captures d'écran, noms de testeurs) est intégré au programme livré au lieu d'être séparé.
7. Le grand dessin de l'onglet Minage (7 288 lignes) contient des branches mortes héritées de Gapcoin et l'identifiant d'une carte graphique précise.
8. Beaucoup de doublons : six façons de calculer une empreinte de fichier, la liste des composants recopiée six fois.
9. Des parties sans aucun test : Number Lens, l'exécution distante « C3 », la passerelle Gold, le choix du mode de démarrage.
10. Rien n'est en français dans l'interface ; quelques messages restent en jargon technique. Total : 1 bloquant, 12 importants, 26 mineurs.

---

Scope: `src/app/`, `src/ui/` (with `render/`, `audit3d/`), `src/update/*.cpp|*.h`, the `src/wallet/` headers used by the UI, `assets/number-lens.html` and the audit 3D assets, plus their tests. Source state: `claude/beta65` at `5fdc4e9` (7 December 2026). Read-only audit: nothing was compiled or fixed.

Legend: **LU** = read and verified in the code. **SUPPOSÉ** = inferred (cost, frequency or runtime behaviour not measured).

## How far the reading went

The component holds about 2.9 MB of C++ (216 files in `src/ui`, 20 in `src/app`). It was not possible to read every line in one session, so the coverage was:

- **Read in full**: `src/app/main.cpp`, `src/update/component_update_service.{h,cpp}`, `src/update/component_catalog.h`, `src/update/code_file_digest.h`, `src/update/update_paths.h`, `src/update/mining_update_resume.h`, `src/ui/component_versions_dialog.{h,cpp}`, `src/ui/component_status_strip.h`, `src/ui/number_lens_view.cpp`, `src/ui/audit3d/audit_native_surface.h`, `src/ui/vanity_runtime.h`, `src/ui/startup_window.h`, `src/app/horizon_gold_gateway.h`, `src/app/horizon_c3_executor.h`, `src/app/horizon_update_selector.h`, `src/app/horizon_startup_role.h`, `src/app/horizon_ui_lease.h`, `src/app/horizon_error_boxes.h`, `src/app/computer_network.h`, `src/wallet/installed_core_binding.h`, `src/wallet/core_bundle.h`, and about ten small UI headers listed under "clean files".
- **Read in part**: `src/ui/mining_canvas.cpp` (constructor, animation clock, legacy-mode branches, factories), `src/ui/vanity_view.cpp` (lines 1–200), `src/ui/wallet_core_view.cpp` (payment flow, 195–235), `src/ui/social_view.cpp` (drafts, 286–355), `src/wallet/core_runtime.cpp` (destructor), `src/app/horizon_light_worker.h` (240–300), `assets/number-lens.html` (bridge script, injection points).
- **Scanned by pattern** across all files in scope: blocking calls (`waitFor*`, `processEvents`, file hashing on the UI thread, modal `exec`), context-free `singleShot` and `connect` lambdas (none found), French text (none found), version numbers or person names in identifiers and comments, headers nobody includes, `.cpp` files missing from CMake (none), files no test references.

The findings below are ranked first by severity, then by impact.

---

## BLOQUANT

### B1 — `src/app/main.cpp:179-2747` — the application is one 2,570-line function (LU)
- **What**: `runHorizon` builds the whole application, the local control socket, the QA driver, the mining controllers, Social, the updater hooks and the shutdown logic in a single function made of nested lambdas. 108 lines are longer than 250 characters, and the longest is 1,353 (for example `2343-2369`, `2356`, `2359`, `2361`, `1533`, `1537`). Some lambdas capture 15–20 variables (`2108`, `2123`, `2303`).
- **Why**: maintainability, review and bug risk. Nobody can review a change in this function line by line, and that breaks the "written in one go by one careful human" standard more than anything else in the component. Two other sessions are editing this file at the same time today, which makes conflicts and silent regressions likely.
- **Fix**: split it into named units, one per concern: `OwnedControlServer` (lines 240-427), a QA driver behind a test build flag (1425-1615), `GoldLightMiningController` (1885-2255), `TestnetWorkerController` (2256-2553), `SocialBinding` (1050-1235), `UpdateRetirement` (2587-2666). Then reformat to one statement per line.

---

## IMPORTANT

### I1 — `src/app/horizon_update_selector.h:82-100`, called from `src/app/main.cpp:442` — up to 1 GiB hashed on the UI thread at every launch after an update (LU; duration SUPPOSÉ)
- **What**: when an old shortcut starts the base package while an update is selected, `selectedUpdateCohort` reads and hashes with SHA-256 every file of every component in the selected update. The limit is `MaxSelectedCohortBytes` = 1 GiB. This runs synchronously after the `QApplication` and the startup window exist. Only `markStartup(1)` pumps events (line 231).
- **Why**: UI thread. The startup window freezes on "Verifying the selected application components" for several seconds after every update, and Windows can mark it "Not responding". Desktop shortcuts point at the base package, so this is the normal case.
- **Fix**: run the verification in `QtConcurrent::run` with the splash still responsive. Alternatively, cache a per-file size and modification-time receipt written at commit time, and fully re-hash only when that receipt changes.

### I2 — `src/ui/vanity_runtime.h:31-47` with `src/ui/vanity_view.cpp:183,187,217,246,257,287,296,333` — the generator is re-hashed on every keystroke (LU)
- **What**: `VanityView::load()` calls `loadVanityRuntime`, which hashes `pgn-vanity-session(.exe)` (up to 64 MB) and `pgn-vanity-gpu.dll` (up to 128 MB) synchronously. `validatePattern()` calls `load()` 140 ms after each edit of the prefix or suffix field, and six other user actions call it too.
- **Why**: UI thread. Typing a vanity pattern stutters or freezes.
- **Fix**: verify the deployment once, on a worker thread, when the page opens. Cache the verified profile and re-check only before launching a search.

### I3 — `src/ui/component_versions_dialog.cpp:366` (`ensureService`) and `src/update/component_update_service.cpp:196-199` — the updater helper is hashed on the UI thread (LU)
- **What**: the first "Check for updates" (or the automatic check when the dialog opens) calls `componentUpdateDeployment`, which reads and hashes the helper (up to 64 MB) on the UI thread. `ComponentStatusStrip::checkSignedUpdates` already does the same work in `QtConcurrent` (`component_status_strip.h:146-156`); the dialog does not.
- **Why**: UI thread. The dialog stalls when it opens.
- **Fix**: reuse the strip's prepared-check pattern: build the deployment in a `QFutureWatcher`, then create the service.

### I4 — `src/wallet/installed_core_binding.h:19-29` with `src/wallet/core_bundle.h:43-71` — the whole Core bundle is hashed on the UI thread when no wallet profile exists (LU; frequency SUPPOSÉ)
- **What**: `refreshComponentVersionsContext` → `installedCoreBinding` → `readCoreBundle` hashes every Core file (up to 256 MB) when `wallet-core.json` is absent. This is the case in Light Miner mode and before wallet setup. The UI thread calls it from `component_status_strip.h:63` (`refreshLocal`, at startup and after each dialog close), `component_status_strip.h:36`, `component_versions_dialog.cpp:324`, and `walletComponentVersionsContext` (`main.cpp:487`, `main.cpp:1635`).
- **Why**: UI thread, at startup and after each use of the updates dialog.
- **Fix**: move `refreshComponentVersionsContext` into the existing `QtConcurrent` jobs (the inventory already runs there), or bind the Core program by its manifest path without re-hashing on the UI thread.

### I5 — `src/update/component_update_service.cpp:404-411` with `src/ui/component_versions_dialog.cpp:190-215,261-275` and `src/ui/component_status_strip.h:54,124` — on Ubuntu the install dialog can stay stuck for good (LU)
- **What**: `DetachedComponentInstall::hasExited()` always returns `false` outside Windows. The "installer closed and its result is unavailable" exit (`missingResult`) therefore never triggers on Linux. If the helper dies before it writes `result.json` or `result-stdout.json`, `resultPoll_` keeps polling every 500 ms forever. Closing the dialog only hides it (`closeEvent`/`reject` while `resultPoll_` is active). Because the dialog object stays alive, the footer strip (`dialog_` not null) also skips every later background update check for the session.
- **Why**: bug, Linux only.
- **Fix**: keep the helper's PID from `startDetached(&pid)` and test it (for example with `kill(pid,0)` plus a check of `/proc/<pid>/stat` start time), or set a generous overall deadline. Add a dialog test for the "installer closed without result" path; it has none today.

### I6 — `src/app/main.cpp:2055-2061` — infinite one-second retry that starts a remote process each time (LU)
- **What**: for a paired GPU, fetching the report retries `fetch(retain)` every 1 s with no limit and no backoff for as long as it fails. Each attempt starts `ssh … powershell.exe`.
- **Why**: risk. While the paired computer is unreachable or the report is missing, Horizon starts a new ssh process every second for each finished ticket.
- **Fix**: add a capped exponential backoff (for example 1 s → 60 s) and a maximum attempt count. Stop when the ticket is no longer current.

### I7 — `src/app/main.cpp:1214-1226` with `src/wallet/chain_bootstrap_import.h:18-25` and `src/wallet/chain_state_snapshot.h:18` — a private host name and an old network in shipped code (LU for the values; "retired network" SUPPOSÉ)
- **What**: Social community access is enabled only for genesis `710b3865…`, with a hard-coded community key and the endpoint `https://alex.tail6acec6.ts.net/pgn-social/v1/access`, a developer laptop's Tailscale name. The Gold testnet genesis in `CMakeLists.txt:766` is `7fb1c946…`, so on the current network this whole block is dead code. The chain bootstrap (`horizon-testnet-epoch3`, heights 22100 and 22489) is pinned to the same old genesis.
- **Why**: risk, dead code and privacy. The binary publishes a private tailnet name, and the code depends on one personal machine.
- **Fix**: remove the epoch-3 block and bootstrap, or move them to a signed deployment configuration (network → community, endpoint). Never hard-code a personal host.

### I8 — `src/app/main.cpp:254-427` and `1425-1615` — the QA driver ships inside the product (LU)
- **What**: the per-PID local socket accepts `show:<section>`, `inspect`, `audit_values` and `audit_graph`. These send synthetic mouse clicks to the mining canvas, start mining (`MiningOn`), fill the vanity prefix `"PGNWizz"` and start generation (`1465-1469`), and save PNG screenshots to `<root>/evidence` synchronously (`1451`, `1459`, `1484`, `1597-1601`). They also call `QApplication::processEvents()` inside a socket `readyRead` handler (`1449`, `1458`, `1482`, `1584`), so a second command can re-enter the handler. Tester names are hard-coded (`1437`: "Reservations-Robert", "-Benxy", "-Wizz").
- **Why**: risk (re-entrancy, test-only control in production), naming, UI thread (PNG encoding).
- **Fix**: move the QA driver to a module compiled only for test builds, or enabled only by an explicit flag. Replace `processEvents` with deferred replies (`QTimer::singleShot(0, …)` plus an asynchronous answer).

### I9 — `src/ui/mining_canvas.cpp` — a 7,288-line class with dead branches inherited from Gapcoin (LU)
- **What**: `ObservatoryCanvas` is always constructed with `legacyR4Mode=true` (`7153`, `7155`, and no test builds it otherwise). The 15 `!m_legacyR4Mode` branches (for example `1170`) and the default `false` are therefore dead. `addLegacyDifficultySample` (`859`), `addLegacyDifficultyCoverage` (`886`) and `setLegacyDifficultyRangeHandler` (`971`) are never called. They feed a Gapcoin series named `"gapcoin-wallet-observations-v1"`. `m_cliPath` is always empty (`273`, `6882`). The constructor hard-codes one developer GPU UUID `GPU-9b4a9af7-…` "to match the teaser" (`280`).
- **Why**: dead code, naming, maintainability.
- **Fix**: remove the legacy-R4 switch and its dead branches, the unused legacy-difficulty API and `cliPath`. Remove the GPU UUID. Split the class into the dashboard, the graph and the device cards.

### I10 — `tests/` — no tests for several parts that matter (LU, by grep of `tests/`)
- **What**: no test references `number_lens_view.{h,cpp}` (on either platform), `assets/number-lens.html`, `horizon_c3_executor.h` (which builds remote PowerShell commands from a JSON file), `horizon_gold_gateway.h`, `horizon_startup_role.h` (persistence of the mode switch), `horizon_light_social.h`, `horizon_portable_social.h`, `social_access_session.h`, `social_remote_access_signer.h`, or `startup_window.h`. Nothing exercises the dialog's "installer closed, result unavailable" path.
- **Why**: missing tests.
- **Fix**: add unit tests at least for `horizonC3Executor` (validation and quoting), `HorizonRoleTransition`, the Number Lens bridge (`pgnNumberLensApply` statuses), and `ComponentVersionsDialog` when the installer exits with no result.

### I11 — `assets/number-lens.html:96` — a 5.6 MB single line with no generator in the repository (LU)
- **What**: line 96 holds 5,655,598 characters of generated HTML, JavaScript and data, including a hard-coded snapshot "PGN TESTNET · BLOCK 27,637". Nothing in `tools/` or `qualification/` produces it.
- **Why**: maintainability (impossible to review or diff) and stale data.
- **Fix**: commit the generator and its inputs, generate the file at build time, and keep the live parts (`pgnNumberLensApply`, lines 596-632) in a readable source file.

### I12 — six separate implementations of "SHA-256 of a file" (LU)
- **Where**: `update/code_file_digest.h:47` (Windows CNG, the right one), `update/component_update_service.cpp:196-199`, `wallet/core_bundle.h:55-65`, `app/horizon_update_selector.h:96-97`, `ui/vanity_runtime.h:31-34`, and `app/horizon_c3_executor.h:138-143`. The last one reads the whole file (up to 64 MB) into memory with `readAll()`, and `main.cpp:2110` calls it every 5 s when `PGN_HORIZON_C3_TRANSPORT` is set.
- **Why**: duplication, and the root cause of I1–I4: every copy runs wherever its caller happens to be, usually the UI thread.
- **Fix**: keep one helper (`codeFileSha256`), and make the verification functions asynchronous, or document them as worker-thread only and assert `QThread::currentThread() != qApp->thread()`.

---

## MINEUR

| # | File:line | What is wrong | Why | Fix | |
|---|---|---|---|---|---|
| M1 | `app/main.cpp:118,123`; `97-100` | `#include <QTableWidget>` appears twice. Four includes lack their `ui/render/` prefix. | Consistency | Remove the duplicate and use full include paths. | LU |
| M2 | `app/main.cpp:481-482`, `1703`, `1722` | A dated developer file `evidence/native-transport-recovered-20261012.json`. `C:\PGN\runtime\current-job\checkpoint` is hard-coded twice, and the `NativeRuntimePaths` set-up is duplicated across the two developer branches. | Dead or duplicate code, version-like name | Remove the developer-legacy path or factor it into one function. | LU |
| M3 | `app/main.cpp:640` | `setStyleSheet` runs every second without first comparing to the current style (lines 588 and 657 do compare). | Performance | Compare before setting, as the other branches do. | LU |
| M4 | `app/main.cpp:842`, `ui/wallet_core_view.cpp:423`, `wallet/setup_selection.h:75`, `ui/mining_canvas.cpp:309`, `ui/render/golden_s6_identity.h:4` | Comments carry people's names, dates, a ticket tag ("A34") and a release tag ("RC7"). | Naming | Describe the behaviour, not the anecdote. | LU |
| M5 | `app/main.cpp:843-844` | `catch(const std::exception&){}` silently ignores a failure to save the devices to resume during a mode switch. | Bug (silent): devices do not restart and nobody is told | Show the error in `roleNotice`, as `finish()` does. | LU |
| M6 | `app/main.cpp:1426`, `1502` | Retired QA sections are still parsed. `section=="MiningOn"||section=="MiningOff"` is always false inside the `NumberLensStatus`/`MiningStatus` branch. | Dead code | Delete both. | LU |
| M7 | `app/main.cpp:2571-2577` | One comment is split around `bindVerificationReceipts`, and the next comment ("read-only viewer…") does not describe the code after it. | Comment inconsistency | Rewrite the comments next to the code they describe. | LU |
| M8 | `app/main.cpp:2156`; `app/horizon_gold_gateway.h:102` | Unnamed magic numbers: CUDA architectures `86`/`120`, port `30330`. | Clarity | Use named constants with a one-line reason. | LU |
| M9 | `app/main.cpp:1253,2100,2485,2513` (and `870`, `893`) | The engine-host path and `.exe` suffix are rebuilt five times. Line 2100 uses `QDir(root)` while the others use `applicationDirPath()`. | Duplication; the two differ when an explicit root argument is given (SUPPOSÉ) | Use one `engineHostPath()` helper based on the running application folder. | LU |
| M10 | `app/main.cpp:2344`; `update/component_update_service.cpp:552`; `ui/component_versions_dialog.cpp:367`; `ui/component_status_strip.h:152`; `app/horizon_c3_executor.h:40,72,76,79`; `ui/vanity_view.cpp:141`; `app/horizon_update_selector.h:97` | User-visible text is not plain English: "exceeded its admitted size", "exceeded its bound", "another Core epoch", "C3 engine identity mismatch", "Loading actual CPU packages…", and "Selected UI fingerprint differs" (raised for any component). | UI text | Rewrite in plain words, for example "The update helper sent an answer that is too large", "This update belongs to a different network", "The paired computer's engine does not match". | LU |
| M11 | `app/horizon_c3_executor.h` (`HorizonC3Executor`, `PGN_HORIZON_C3_TRANSPORT`); `ui/render/golden_s6_identity.h` (`GoldenS6Identity`, `CrosscoinX008Engine`, `CrosscoinX010Cuda`); `ui/mining_canvas.cpp:4260,4584` (`liveV11`), `:298` (`device-card-collapsed-v3`); `ui/number_lens_view.cpp:40` (`number-lens-v1`); `ui/prototype_community_atlas.h`, `main.cpp:716,810` (`prototype-observations.sqlite`); `ui/vanity_view.cpp:139` (`pgn-vanity-gpu-wizz-3090`); `Frontier*` types | Cryptic or version-numbered names, a tester's name, and an old product name. | Naming | For example `PairedComputeHost`, `liveTelemetry`, `community_atlas.h`; drop the version suffixes from identifiers. | LU |
| M12 | `ui/render/golden_s6_identity.h` (included at `mining_canvas.cpp:55`, never used); `ui/social_navigation.h` (never included, duplicates `main.cpp:691`); `wallet/wallet_port.h` (never included); `update/component_catalog.h:83` `publishedPackages` (used only by `tests/component_catalog_test.cpp`) and the branch that depends on it at `ui/component_status_strip.h:105-108`; `ui/startup_window.h:3` (`QEventLoop`) | Dead code and unused includes. | Dead code | Delete them, together with the test that keeps `publishedPackages` alive. | LU |
| M13 | `update/component_update_service.cpp:164/505`, `289/300`, `48-65` with `ui/component_versions_dialog.cpp:198-204`; component ids `{"ui","core","gpu","cpu"}` in `component_versions_dialog.cpp:35`, `component_status_strip.h:174`, `component_update_service.cpp:230`, `component_catalog.h:19`, `horizon_update_selector.h:65,84` | Lists of actions, restoration states and component ids, and the "terminal result" test, are copied in several places. | Duplication | Keep one set of named constants in `update/`. | LU |
| M14 | `update/component_update_service.cpp:211-212`, `ui/component_status_strip.h:116-117,211-212`, `app/main.cpp:2631` | Program logic depends on the prefix of English messages ("GitHub update service…", "Cannot reach the update server", "Unknown update operation"). | Risk: rewording a message breaks retries | Return a typed error code alongside the text. | LU |
| M15 | `update/component_update_service.cpp:209-233` vs the rest of the file; the component overall | Three coding styles: 1-space dense one-liners, 4-space formatted code, and very long lines. | Consistency | Run one formatter configuration (`.clang-format`) over the component. | LU |
| M16 | `update/component_update_service.cpp:499`; `app/horizon_gold_gateway.h:81-86`; `ui/vanity_view.cpp:164`; `wallet/core_runtime.cpp:409` | Destructors block the UI thread: up to 1 s, 2.5 s, 1.5 s per process, and the full duration of a Core profile verification. | UI thread at shutdown | Ask processes to stop asynchronously before `aboutToQuit`, and do not join on the UI thread. | LU |
| M17 | `update/component_update_service.cpp:534-536` | The connection to `cleanup->process_` `stateChanged` is never disconnected, so one connection accumulates per preparation. | Connection leak (the `launch` guard makes it harmless) | Use a single-shot connection (`Qt::SingleShotConnection`). | LU |
| M18 | `ui/component_status_strip.h:32-43` | The wallet profile is polled every second (read plus SHA-256). | Performance | Use a `QFileSystemWatcher` with a slow fallback timer. | LU |
| M19 | `ui/audit3d/audit_native_surface.h:144-145`, `:55` | A Number Lens packet over 528 KB is dropped silently, so the view stays on "Loading". The 90 MB resource limit leaves little room for the 77.5 MB `.glb` asset. | Bug (silent) | Send an "unavailable: too large" status instead, and document or raise the limit. | LU |
| M20 | `ui/number_lens_view.cpp:49-68` vs `191-208` | The Windows and Linux views duplicate the same `refresh()` logic. | Duplication | Keep one shared controller with a small platform "present" function. | LU |
| M21 | `app/horizon_gold_gateway.h:48-53,129-155` | A crashing gateway is restarted every 2.5 s with no backoff. | Risk (crash loop) | Add an exponential backoff and record a diagnostic. | LU |
| M22 | 42 files in `src/ui` (134 `setStyleSheet`/`repaint` calls); `'Segoe UI'` hard-coded | Inline styles with hard-coded colours are spread out even though `panel_style.h` and `horizon_workspace_style.h` exist. Segoe UI is forced on Ubuntu too. | Consistency | Centralise the palette and use the platform's system font. | LU |
| M23 | `app/main.cpp:1933` with `app/computer_network.h:8` | `QNetworkInterface::allInterfaces()` runs on the UI thread on every Light Miner change that carries a problem message. | UI thread (cost SUPPOSÉ) | Cache the result for a few seconds. | LU |
| M24 | `ui/mining_canvas.cpp:334-337` | The code re-applies a constant 125 ms interval that never changes. | Dead code | Delete it. | LU |
| M25 | `app/main.cpp:2680-2718` | Positional QA capture arguments (`argv[3]`, `argv[4]`) sit in the normal startup path and overlap with the meaning of `argv[1]`/`argv[2]`. | Risk and clarity | Use named options, or move them into the test driver (I8). | LU |
| M26 | `ui/component_versions_dialog.cpp:412-414` | On Windows, `#ifdef … return;` skips file verification before preparing an update, leaving the code below unreachable on that platform, with no comment explaining why. | Clarity | Explain why (the helper verifies the files on Windows) or unify the two paths. | LU |

---

## Clean files (read, no finding)

`app/horizon_ui_lease.h`, `app/horizon_error_boxes.h`, `app/computer_network.h` (the function itself; see M23 for how it is called), `app/horizon_startup_role.h` (the `startup-role.v1` file name is a data-format tag, which is acceptable), `update/update_paths.h`, `update/mining_update_resume.h`, `update/code_file_digest.h`, `wallet/installed_core_binding.h` and `wallet/core_bundle.h` (correct in themselves; the problem is their UI-thread callers, see I4), `wallet/currency_units.h`, `ui/mining_worker_close_guard.h`, `ui/mining_control_binding.h`, `ui/throttle_badge.h`, `ui/booking_labels.h`, `ui/panel_style.h`.

Positive checks across the whole scope: no French text in the UI; no `QTimer::singleShot` or `connect` lambda without a context object; no `.cpp` file missing from CMake; the payment confirmations in `wallet_core_view.cpp:210-224` re-check the `QPointer` after each modal box; the Number Lens page writes live data with `textContent`, never `innerHTML`; the WebView2 surface blocks navigation, downloads, permissions and external requests.

## Counts

- BLOQUANT: 1
- IMPORTANT: 12
- MINEUR: 26
