# Prime Gap Network
### Community-driven prime-gap research

A prime gap is the distance between two consecutive prime numbers. Prime Gap Network (PGN) shares the search for unusually large gaps between volunteers, checks every result, and keeps the evidence on a blockchain.

PGN was conceived by **Rob Smith**, known as **robert44444uk** in the prime-gap community. Robert decides the scientific and network rules. Wizz writes the software.

**[Download for Windows](https://github.com/wizz13150/prime-gap-network/releases/download/horizon-windows/PGN-Horizon-157-Windows-x64.zip)** · **[Download for Ubuntu and Debian](https://github.com/wizz13150/prime-gap-network/releases/download/horizon-linux/PGN-Horizon-157-Linux-x64.tar.gz)** · [All downloads](#download) · [Wiki](https://github.com/wizz13150/prime-gap-network/wiki) · [Tester guide](docs/TESTING.md) · [Discord](https://discord.gg/qZ2DerDMXQ) · [Community website](https://wizz13150.github.io/prime-gap-network.github.io/)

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

**Beta 157** · click your file, it downloads at once:

| | Windows | Ubuntu 24.04 and Debian 13 |
| --- | --- | --- |
| **PGN Horizon** | [PGN-Horizon-157-Windows-x64.zip](https://github.com/wizz13150/prime-gap-network/releases/download/horizon-windows/PGN-Horizon-157-Windows-x64.zip) | [PGN-Horizon-157-Linux-x64.tar.gz](https://github.com/wizz13150/prime-gap-network/releases/download/horizon-linux/PGN-Horizon-157-Linux-x64.tar.gz) |
| **PGN CLI** | [PGN-CLI-157-Windows-x64.zip](https://github.com/wizz13150/prime-gap-network/releases/download/cli-windows/PGN-CLI-157-Windows-x64.zip) | [PGN-CLI-157-Linux-x64.tar.gz](https://github.com/wizz13150/prime-gap-network/releases/download/cli-linux/PGN-CLI-157-Linux-x64.tar.gz) |
| **PGN headless** | [PGN-Headless-157-Windows-x64.zip](https://github.com/wizz13150/prime-gap-network/releases/download/headless-windows/PGN-Headless-157-Windows-x64.zip) | [PGN-Headless-157-Linux-x64.tar.gz](https://github.com/wizz13150/prime-gap-network/releases/download/headless-linux/PGN-Headless-157-Linux-x64.tar.gz) |

- **PGN Horizon** is the full application: mining, wallet, block explorer and views of the results.
- **PGN CLI** mines and runs a node from a terminal. [`pgn`](https://github.com/wizz13150/prime-gap-network/wiki/PGN-CLI) shows a live screen with a menu.
- **PGN headless** does the same on a computer without a screen, and can start with it. [`pgn-headless`](https://github.com/wizz13150/prime-gap-network/wiki/PGN-Headless) gives the orders.

Not sure? Take PGN Horizon. On Windows, extract the whole ZIP, then run `PGN-Horizon.exe`. It updates itself afterwards.

Each file has [its own page](https://github.com/wizz13150/prime-gap-network/releases) with its first steps, its notes and its checksum.

The wiki guides you through the [installation and the first start](https://github.com/wizz13150/prime-gap-network/wiki/Getting-Started). The [tester guide](docs/TESTING.md) adds what to check and how to report a problem.

## Graphics cards

On Windows and on Linux, with the driver of the maker:

| Cards | Program | State |
| --- | --- | --- |
| **GeForce RTX 50**: all models from the 5050 to the 5090 | CUDA | Confirmed on real cards |
| **GeForce RTX 40**: all models from the 4060 to the 4090 | CUDA | Not yet confirmed by a tester |
| **GeForce RTX 30**: all models from the 3050 to the 3090 Ti | CUDA | Confirmed on real cards |
| **GeForce RTX 20**: 2060, 2060 Super, 2070, 2070 Super, 2080, 2080 Super, 2080 Ti | CUDA | New in Beta 154, not yet confirmed by a tester |
| **GeForce GTX 16**: 1650, 1650 Super, 1660, 1660 Super, 1660 Ti | CUDA | New in Beta 154, not yet confirmed by a tester |
| **GeForce GTX 10**: 1070, 1070 Ti, 1080, 1080 Ti | OpenCL | New in Beta 154, not yet confirmed by a tester |
| **Radeon RX 9000**: 9060 XT, 9070 GRE, 9070, 9070 XT | OpenCL | New in Beta 154, not yet confirmed by a tester |
| **Radeon RX 7000**: 7700 XT, 7800 XT, 7900 GRE, 7900 XT, 7900 XTX | OpenCL | New in Beta 154, not yet confirmed by a tester |
| **Radeon RX 6000**: 6700 XT, 6750 XT, 6800, 6800 XT, 6900 XT, 6950 XT | OpenCL | New in Beta 154, not yet confirmed by a tester |
| **Intel Arc**: A580, A750, A770, B570, B580 | OpenCL | New in Beta 154, not yet confirmed by a tester |
| **Workstation cards**: RTX A2000 to A6000, RTX 2000 to 6000 Ada, RTX PRO 2000 to 6000 Blackwell | CUDA | Not yet confirmed by a tester |

A card new in Beta 154 first searches ranges whose gaps are known. It mines only if it finds every one of them, and fast enough for a ticket to end within its two hours.

## Known limits

- **No mining on the processor.** Mining needs one of the graphics cards above. A computer without one can still run a Full Node.
- **One Horizon for each computer that mines.** Install it on each of them. **Your computers**, in the profile menu, then links them. Each computer decides, card by card, whether the others may see it, start it, or stop it after its ticket.
- **No mining on older cards.** GeForce GTX 1060 and below, GTX 900, Radeon RX 5600 XT and below, and the graphics built into a processor are not supported.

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
