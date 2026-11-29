# Prime Gap Network

Prime Gap Network (PGN) coordinates a continuous search for gaps between consecutive primes. Rob Smith, known as **robert44444uk** in the prime-gap community, conceived PGN and develops its scientific and network rules. Wizz develops the software.

- [Community website](https://wizz13150.github.io/prime-gap-network.github.io/)
- [Discord](https://discord.gg/qZ2DerDMXQ)
- [Horizon releases](https://github.com/wizz13150/prime-gap-network/releases)
- [Prime Gap Scout](https://github.com/wizz13150/prime-gap-scout), the standalone search tool

## PGN Horizon

Horizon brings mining, ticket and audit history, the wallet, network charts, and the Number Lens together in one application. Both mining modes use the same search engine and network rules.

| Mode | Network connection |
| --- | --- |
| Light Miner | Uses a configured Gold gateway and runs without synchronizing a local copy of the blockchain. |
| Full Node | Runs PGN Core locally, synchronizes and validates the chain, and can serve Light Miners with a configured Gold gateway. |

A Full Node can synchronize and serve requests while mining is off. Turn on a supported device in Mining to run searches and assigned audits.

## Gold testnet

1. Install the Horizon release for your platform and open the application.
2. Choose **Light Miner** or **Full Node**. In Full Node, wait for Core to validate the chain. In Light Miner, wait for the configured gateway to connect.
3. Open **Wallet** and set up a testnet receiving account.
4. Open **Mining** and enable your GPU. Use **Network Work** to follow tickets, pending slots and audit verdicts.

The testnet uses **tPGN**. The wallet shows immature rewards separately from balances available to spend. Keep your wallet keys and Core RPC credentials private.

Completed tickets enter off-chain audit coordination as their reports arrive. The chain records Gold blocks and the evidence needed to verify them. A new Full Node synchronizes and verifies the chain from the blocks. Network Work shows reports and audit verdicts available from the connected network.

## Component updates

Horizon distributes the interface, Core, GPU runtime and CPU runtime as four individually updatable components. The updater verifies its signed catalogue and the compatibility of selected components before it installs them. Keep your wallet and work data in their user data locations so that Horizon can resume work after an update.

See [Building Horizon](docs/BUILDING.md) for the toolchain, source build and runtime packaging.
