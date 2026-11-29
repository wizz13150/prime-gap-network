# Prime Gap Network
### Community-driven prime-gap research

Prime Gap Network (PGN) is a collaborative initiative conceived by **Rob Smith**, known as **robert44444uk** in the prime-gap community. Robert develops the scientific and network rules; Wizz works on the software implementation.

[Community website](https://wizz13150.github.io/prime-gap-network.github.io/) · [Discord](https://discord.gg/qZ2DerDMXQ) · [Standalone Scout](https://github.com/wizz13150/prime-gap-scout)

## Two separate applications

**Prime Gap Scout** is the standalone prime-gap search tool. It needs no wallet, blockchain or PGN network. Its releases and console documentation belong to the [Scout repository](https://github.com/wizz13150/prime-gap-scout).

**PGN Horizon** is the network client in this repository: an integrated wallet, optimized search engines, automatic work tickets, independent audits, and views of network evidence. It owns its engine runtime and does not require an installed Scout application.

## Horizon in use

<table>
<tr><th>Mining</th><th>Tickets + Audits</th></tr>
<tr>
<td width="50%"><a href="docs/images/horizon-mining.png"><img src="docs/images/horizon-mining.png" alt="Horizon mining: live GPU activity, discoveries and ticket progress" width="960"></a></td>
<td width="50%"><a href="docs/images/horizon-audits.png"><img src="docs/images/horizon-audits.png" alt="Horizon network work: animated audit entities, ticket Atlas and verified results" width="960"></a></td>
</tr>
</table>

Select either image to view it at full resolution. These captures show Horizon during earlier supervised testnet sessions.

**Mining replay.** Horizon UI231 replays three public testnet Gold results, including the 1,414 gap from ticket 3570. The session totals cover these samples. Progress and rates are illustrative.

![A 1414 prime gap appears in the Best and Recent tables as Horizon visualizes the discovery](docs/images/horizon-mining-ui231.gif)

## Gold testnet beta

[Beta release](https://github.com/wizz13150/prime-gap-network/releases/tag/horizon-gold-testnet-components) · [Tester guide](docs/TESTING.md)

- [Windows x64](https://github.com/wizz13150/prime-gap-network/releases/download/horizon-gold-testnet-components/PGN-Horizon-Gold-Beta-Windows-x64.zip)
- [Ubuntu 24.04 x64](https://github.com/wizz13150/prime-gap-network/releases/download/horizon-gold-testnet-components/PGN-Horizon-Gold-Beta-Ubuntu24.04-x64.tar.gz)

### Join the Gold testnet

1. Extract the complete archive. On Windows, launch **PGN-Horizon.exe**. On Ubuntu, run `./launch-horizon.sh` from the extracted folder. Core and the engine runtimes are included.
2. Choose **Light Miner** to work through the Gold gateway or **Full Node** to synchronize and validate the Gold chain locally. A Full Node can run with mining switched off.
3. In **Wallet**, create or select a wallet for this testnet. Choose your public name in **Profile**.
4. In **Mining**, turn on a supported GPU. Assigned audits run as part of the normal work cycle. Follow progress and verdicts in **Network Work**. Keep wallet files, keys and RPC credentials private.

This beta joins the Gold testnet. Ticket and audit coordination runs outside the chain. Gold blocks carry the evidence required by consensus. The testnet currency is **tPGN**.

### Whole-audit progress in earlier previews

Interface **2026.11.8.99** / GPU runtime **2026.11.8.34** / Core **2026.11.8.5** preserve results across the internal partitions of the same audit. Results reset when the audit changes or research begins. The first two actually observed audits fill the first two progress sections; additional audits use orange sections retained throughout research. Current-step and cycle ETA are estimates; unavailable future quantities keep the cycle ETA unknown rather than inventing a time.

The Network Work scene is preloaded during application startup. Names are centered, the resize minimum preserves their visibility, Reset view restores the initial pane size, and transient messages do not shift the layout. The application window can move beyond screen edges without forced recentering. Statistics use stable typography. Scene framing follows the pane height. The pane resize no longer causes lateral jumps. Further character gesture work is paused.

Startup diagnostics retain a bounded structured failure through process exit and into an export started afterwards: startup stage, failing resource basename, OS error and relevant call sites. This path has been tested using the actual frozen host through native process capture and ZIP export. It does not establish the cause of Robert's machine-specific startup failure. Diagnostics are optional and are never a prerequisite for mining.

In the earlier testnet, Core **2026.11.9.8** retained the elapsed-time difficulty controller activated at ledger height **3456**: median chain time, a 30-minute response scale and merit floor 21. The transition and decline between Golds were observed on that testnet, which used a separate genesis and recorded coordination activity on its ledger.

Core 8 avoids reconstructing the audit ledger when no audit settlement is due. On a retained 3,760-record chain, level-4 verification of eight blocks took 21.25 seconds before and 6.98 seconds after, with identical native state. This measures block verification, not GPU search throughput.

### What Horizon provides

- Optimized NVIDIA CUDA search images for SM86/SM120 and 67–95-bit intervals, with four memory profiles. The current network search domain begins inside the 68-bit band and ends at 2⁹⁵, exclusive.
- Automatic tickets, durable audit commitments, report disclosure and independently assigned checks. Discovery, audit acceptance and payment are shown as separate states.
- A real testnet wallet using **tPGN**, including available and immature balances, send/receive and wallet management. There is no conversion into mainnet PGN.
- Best/Recent results, shared device cards, ticket/audit evidence, network history, and an Atlas with a graduation for every bit in its complete-domain view.
- Optional signed updates for the interface, Core, GPU runtime and CPU runtime. The updater verifies payloads and preserves wallet data; updates are not forced. The updater fetches component archives. Use the portable Windows or Ubuntu download to install Horizon.
- Manual diagnostic ZIP export and scientific CSV export in **Number Lens → Native GPU observations → Export results (CSV)**. Exact gap endpoints, gap-size counts and provenance are retained for completed searches. Historical missing populations are disclosed, never invented.

### Qualification and remaining scope

Controlled laboratory clients have exchanged blind audit commitments and revealed matching answers. A normal isolated controller recovered its retained work and automatically published an accepted Gold, crediting **171 immature tPGN** to its wallet. These are controlled laboratory identities, not independently operated human testers or exhaustive power-loss testing.

CPU network operation/Huge pages and physical SM120 performance need wider qualification. Windows Huge pages require the account's **Lock pages in memory** right and a new sign-in; the assisted privilege-grant flow is not included. The CPU card reports real allocation status rather than assuming it is enabled.

The Gold beta records Gold blocks on its chain. Audits and Gold verification are active. Large-network load and complementary pseudoprime recovery remain under study.

**Ubuntu:** the portable archive contains Horizon, Core and the engine runtimes. Install the Qt 6 runtime libraries and a desktop Secret Service for the Light Miner wallet. Run `./launch-horizon.sh`. In qualification on Ubuntu 24.04, a fresh Full Node validated 24 Gold blocks and a fresh Light Miner received a testnet ticket. CUDA throughput on native Ubuntu hardware remains to be measured. For a source build, follow the [Linux build instructions](docs/BUILDING.md#coherent-linux-testnet-build).

## Recovery and diagnostic updates in earlier previews

Interface **2026.11.9.106**, Core **2026.11.9.8** and GPU runtime **2026.11.9.41** retain current-network templates, bounded startup failure traces and automatic work resumption after an update. The updater distinguishes local connection failures from server outages, retries a temporary HTTP 500/502/503/504 once only before any response bytes are delivered, verifies downloaded components, installs them as a coherent code cohort and retains a recovery path. Fresh installations keep the Core configuration in the user configuration directory and mining state in the separate user data directory; both paths survive a component update. Linux updates preserve the launcher’s execute permission, and rollback looks up Core ownership in its configured directory. Diagnostics remain optional. Robert's machine-specific startup failure has not yet been confirmed resolved.

The audit scene is still under visual revision. The native scene/Atlas trajectory integration and Robert's physical SM120 startup remain unqualified. Clean source CI builds every default target, runs the registered tests, and preserves the test log.

Audit scheduling now exposes the five independent partitions of a confirmed audit to the existing bounded GPU queue, rather than hiding subsequent partitions behind the first result. An explicit testnet laboratory option permits two locally owned audit signing identities to share that same visible worker; it is disabled by default, rejects mainnet, and does not claim economic independence. In the controlled normal-worker observation, 12 further audits passed while pending computation fell from 328 to 318 over 277 seconds. This is a measured mixed-work window, not a pure-GPU throughput benchmark or an independent-human network qualification.

Windows output retention now defers acknowledgement collection if an atomic ACK replacement briefly denies the metadata read. Unacknowledged files remain byte-identical; a later valid ACK reclaims the sealed prefix. This changes transport recovery, with no wait in the GPU output path and no change to search arithmetic. The 19 source contracts include forced transient-read failures and live reader/rotation/ACK concurrency.

## Search performance

Reference measurements for the retained active computation pipeline on an **RTX 3090**, at **1500 MHz core / 5001 MHz memory**:

| Search width | Positions per second |
| --- | ---: |
| 68 bits | 1,003.52 billion |
| 80 bits | 782.51 billion |
| 95 bits | 575.23 billion |

A position is an integer search position advanced, not a primality test. These are component reference measurements, not promises for a different GPU or for end-to-end network throughput including auditing, reporting and waiting. Scout documents the complete bit-by-bit reference table.

## Why prime gaps?

A prime gap is the distance between consecutive prime numbers. Searching for unusually large gaps combines mathematical questions with substantial computational work. PGN aims to coordinate that effort, preserve evidence, and make the results accessible to researchers and volunteer contributors.

The network design separates discovery from verification. A returned range report is committed before its audit answers are disclosed; accepted scientific results require the configured independent checks. A displayed candidate or a completed local ticket does not by itself establish network acceptance or payment.

## Building and reviewing the software

The application source is in `src/`; the Core fork is in `wallet/riecoin-core-upstream-v2606/`. Qualified optimized CUDA input sources are in `src/engine/prime_gap_native/`, accompanied by their input manifest. This snapshot excludes retired independent search prototypes from the runtime source export.

See [build instructions and provenance](docs/BUILDING.md) and [preview qualification](docs/QUALIFICATION.md). Build outputs require their own qualification before replacing the pinned runtime images. A successful compilation is not a new performance or compatibility certification.

Wallets, private keys, authentication cookies, local mining history and operator-specific runtime configuration are not repository contents.

## Background and community records

The software effort began in late July 2026 as an update to Gapcoin software, then expanded to work involving Riecoin and Primecoin. Contact with Robert opened the collaboration around his PGN initiative.

The [development copy of the historical community range register](data/community/README.md) is retained for provenance. Existing records remain under their maintainers' stewardship. They are distinct from automatic PGN tickets; Horizon does not offer manual network reservations.

## Get involved

Researchers, developers and volunteer testers are welcome. Introduce yourself in the [PGN Discord community](https://discord.gg/qZ2DerDMXQ). For troubleshooting, share only the public information and diagnostic export relevant to your issue. Never send a private key or wallet file.

## Acknowledgements

- **Rob Smith (robert44444uk)** — originator of PGN and its scientific and network design.
- **Wizz** — software implementation and integration.
- **Brian Kehrig** — original [prime-gaps-cuda](https://github.com/briankehrig/prime-gaps-cuda) work on which the CUDA prime-gap search engines used by Scout and Horizon build.
- **Périg** — original modular arithmetic acknowledged by Brian's project, retained in the search-engine lineage.
- The upstream Riecoin, Bitcoin, Gapcoin and mathematical software contributors whose work underpins the project. Existing component licence and copyright notices are retained in their respective source trees and distribution notices.
