# Prime Gap Network
### Community-driven prime-gap research

A prime gap is the distance between two consecutive prime numbers. Prime Gap Network (PGN) shares the search for unusually large gaps between volunteers, checks every result, and keeps the evidence on a blockchain.

PGN was conceived by **Rob Smith**, known as **robert44444uk** in the prime-gap community. Robert decides the scientific and network rules. Wizz writes the software.

[Download](https://github.com/wizz13150/prime-gap-network/releases) · [Tester guide](docs/TESTING.md) · [Discord](https://discord.gg/qZ2DerDMXQ) · [Community website](https://wizz13150.github.io/prime-gap-network.github.io/)

**This is a test network.** Its coins, tPGN, have no value.

## PGN Horizon

PGN Horizon is the application of the network. It contains the search engine, a wallet, a full node, a block explorer, and views of the results.

1. **Ticket.** Horizon reserves a range of numbers for your graphics card and searches it completely.
2. **Audit.** The result is checked by two audits before it is accepted.
3. **Gold.** A gap above the current target is a Gold. Each Gold makes one block. Smaller remarkable gaps, called rosettes, are recorded and rewarded too.

Horizon runs in one of two modes:

- **Full Node** keeps and checks its own copy of the chain. It can mine, or run without mining.
- **Light Miner** mines without a copy of the chain. It finds full nodes on the network by itself.

## Download

Get the latest version from the [releases page](https://github.com/wizz13150/prime-gap-network/releases):

| System | File |
| --- | --- |
| Windows, 64-bit | `PGN-Horizon-<version>-Windows-x64.zip` |
| Ubuntu 24.04, 64-bit | `PGN-Horizon-<version>-Ubuntu24.04-x64.tar.gz` |

`PGN-Horizon-<version>-SHA256SUMS.txt` holds the checksums. The files named `components` are for the built-in updater: do not download them by hand.

The [tester guide](docs/TESTING.md) explains the installation and the first start.

## Graphics cards

| NVIDIA card | Windows | Ubuntu 24.04 |
| --- | --- | --- |
| RTX 30 series | Yes | Yes |
| RTX 40 series | Yes, not yet confirmed by a tester | No |
| RTX 50 series | Yes | Yes |

## Known limits

- **No mining on the processor.** Mining needs one of the graphics cards above. A computer without one can still run a Full Node.
- **One Horizon for each computer that mines.** Install it on each of them. **Your computers**, in the profile menu, then links them. Each computer decides, card by card, whether the others may see it, start it, or stop it after its ticket.
- **No RTX 40 on Ubuntu.** Use Windows with these cards for now.
- AMD and Intel cards, and NVIDIA cards older than the RTX 30 series, are not supported.

## Prime Gap Scout

[Prime Gap Scout](https://github.com/wizz13150/prime-gap-scout) is a separate search tool. It needs no wallet, no blockchain and no network. Horizon does not need Scout.

## Source code

- `src/`: Horizon and its engine.
- `src/engine/prime_gap_native/`: the CUDA search programs.
- `wallet/riecoin-core-upstream-v2606/`: the node, based on Riecoin Core.

See the [build instructions](docs/BUILDING.md). The historical [community range register](data/community/README.md) is kept for reference. It is separate from the tickets of the network.

## Get involved

Researchers, developers and testers are welcome on [Discord](https://discord.gg/qZ2DerDMXQ). Never send anyone a private key or a wallet file.

## Acknowledgements

- **Rob Smith (robert44444uk)**: originator of PGN, its scientific and network design.
- **Wizz**: software implementation and integration.
- **Brian Kehrig**: original [prime-gaps-cuda](https://github.com/briankehrig/prime-gaps-cuda) work, on which the CUDA search engines of Scout and Horizon build.
- **Périg**: original modular arithmetic acknowledged by Brian's project.
- The Riecoin, Bitcoin, Gapcoin and mathematical software contributors whose work underpins the project. Their licence and copyright notices are kept in their source trees.
