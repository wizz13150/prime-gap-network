# Prime Gap Network
### Community-driven prime-gap research

A prime gap is the distance between two consecutive prime numbers. Prime Gap Network (PGN) shares the search for unusually large gaps between volunteers, checks every result, and keeps the evidence on a blockchain.

PGN was conceived by **Rob Smith**, known as **robert44444uk** in the prime-gap community. Robert decides the scientific and network rules. Wizz writes the software.

[Download](https://github.com/wizz13150/prime-gap-network/releases) · [Wiki](https://github.com/wizz13150/prime-gap-network/wiki) · [Tester guide](docs/TESTING.md) · [Discord](https://discord.gg/qZ2DerDMXQ) · [Community website](https://wizz13150.github.io/prime-gap-network.github.io/)

**This is a test network.** Its coins, tPGN, have no value.

![PGN Horizon, Home: the last 24 hours, the cards at work, the wallet and the chain headlines](docs/images/home.png)
*PGN Horizon opens on Home. Names and amounts are examples.*

## PGN Horizon

PGN Horizon is the application of the network. It contains the search engine, a wallet, a full node, a block explorer, and views of the results.

1. **Ticket.** Horizon reserves a range of numbers for your graphics card and searches it completely.
2. **Audit.** The result is checked by two audits before it is accepted.
3. **Gold.** A gap above the current target is a Gold. Each Gold makes one block. Smaller remarkable gaps, called rosettes, are recorded and rewarded too.

Horizon runs in one of two modes:

- **Full Node** keeps and checks its own copy of the chain. It can mine, or run without mining.
- **Light Miner** mines without a copy of the chain. It finds full nodes on the network by itself.

![Mining: one tile for each card, and the search moving through its ticket](docs/images/mining.png)
*Mining. Each card has its own tile; the line below follows the search through its ticket.*

| Tickets and audits | Block explorer |
| --- | --- |
| [![Network work: the pace of the network, every ticket and its two audits](docs/images/network-work.png)](docs/images/network-work.png) | [![Block explorer: a Gold block, its merit and its payments](docs/images/explorer.png)](docs/images/explorer.png) |
| Every ticket of the network, with its two audits. | Every Gold block, its merit, and who it paid. One miner name is an example. |

| Number Lens | Chat |
| --- | --- |
| [![Number Lens: questions about the gaps, answered with the data of the chain](docs/images/number-lens.png)](docs/images/number-lens.png) | [![Chat: channels, messages and members](docs/images/chat.png)](docs/images/chat.png) |
| Questions about prime gaps, answered with the real gaps of the chain. | Talk with the other miners. People, messages and link are examples. |

The [wiki](https://github.com/wizz13150/prime-gap-network/wiki) explains every screen.

## Download

Get the latest version from the [releases page](https://github.com/wizz13150/prime-gap-network/releases):

| System | File |
| --- | --- |
| Windows, 64-bit | `PGN-Horizon-<version>-Windows-x64.zip` |
| Ubuntu 24.04, 64-bit | `PGN-Horizon-<version>-Ubuntu24.04-x64.tar.gz` |
| Debian 13, 64-bit, without a window | the Ubuntu file |

`PGN-Horizon-<version>-SHA256SUMS.txt` holds the checksums. The files named `components` are for the built-in updater: do not download them by hand.

Horizon also runs without a window, on a server for example: the `pgn` command starts it, follows it and closes it from a terminal. See [Horizon from a terminal](https://github.com/wizz13150/prime-gap-network/wiki/Command-Line).

The wiki guides you through the [installation and the first start](https://github.com/wizz13150/prime-gap-network/wiki/Getting-Started). The [tester guide](docs/TESTING.md) adds what to check and how to report a problem.

## Graphics cards

| NVIDIA card | Windows | Ubuntu 24.04 |
| --- | --- | --- |
| RTX 30 series | Yes | Yes |
| RTX 40 series | Yes, not yet confirmed by a tester | Yes, not yet confirmed by a tester |
| RTX 50 series | Yes | Yes |

## Known limits

- **No mining on the processor.** Mining needs one of the graphics cards above. A computer without one can still run a Full Node.
- **One Horizon for each computer that mines.** Install it on each of them. **Your computers**, in the profile menu, then links them. Each computer decides, card by card, whether the others may see it, start it, or stop it after its ticket.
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
