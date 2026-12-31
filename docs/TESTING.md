# PGN Horizon tester guide

This guide is for the Gold testnet. Its coins, tPGN, have no value.

## 1. Before you start

To mine, you need Windows, Ubuntu 24.04 or Debian 13, 64-bit, a graphics card and its driver:

- GeForce RTX 50, 40, 30 and 20, GTX 16, and the GTX 10 from the 1070; Radeon RX 9000, 7000 and 6000; Intel Arc. The [list](https://github.com/wizz13150/prime-gap-network/wiki/System-Requirements#graphics-cards) names each model.
- Only RTX 30 and RTX 50 cards are confirmed by testers. With any other, tell us if it works for you.

Without such a card, you can still run a Full Node.

## 2. Install

Download PGN Horizon for [Windows](https://github.com/wizz13150/prime-gap-network/releases/download/horizon-windows/PGN-Horizon-157-Windows-x64.zip) or for [Ubuntu and Debian](https://github.com/wizz13150/prime-gap-network/releases/download/horizon-linux/PGN-Horizon-157-Linux-x64.tar.gz). The terminal and server versions are on the [download page](https://wizz13150.github.io/prime-gap-network.github.io/download.html).

**Windows**

1. Extract the whole `PGN-Horizon-<version>-Windows-x64.zip`.
2. Run `PGN-Horizon\PGN-Horizon.exe`.

**Ubuntu 24.04 and Debian 13**

```sh
sudo apt install ca-certificates qt6-qpa-plugins libqt6webenginewidgets6 libqt6webenginecore6-bin libsecret-1-0
tar -xzf PGN-Horizon-<version>-Linux-x64.tar.gz
cd PGN-Horizon
./launch-horizon.sh
```

Start Horizon from your normal account, not with `sudo`. In Light Miner mode, Horizon keeps its signing key in the Secret Service of your desktop (for example GNOME Keyring). PGN CLI and PGN headless, on a computer without an open keyring, keep the key in a file that only your account can read.

## 3. First start

1. Choose the mode. **Full Node** keeps its own copy of the chain and is the default. **Light Miner** mines without it. You can switch later; Horizon restarts.
2. Open **WALLET** and set up a receiving address. Your rewards are paid there.
3. Choose your public name in the profile, at the top right.
4. Open **01 MINING** and turn your card on.

No registration or approval is needed.

A Full Node uses TCP port **31569**. Opening it in your firewall or router lets other nodes reach yours. You can mine without doing so.

## 4. Follow your work

- **01 MINING**: your card, its current ticket and the gaps it finds.
- **02 NETWORK WORK**: the tickets and audits of the network.
- **03 NUMBER LENS**: the gaps published on the chain.
- **WALLET**: your balance and the block explorer. New rewards must mature before you can spend them.

To export your own results, open the profile menu at the top right, then **Scientific archive** > **Native GPU observations** > **Export results (CSV)**.

## 5. Use several computers

Install Horizon on each computer and give each of them time to join the network. Then:

1. On both computers, open the profile menu, at the top right, then **Your computers** > **Add another computer**.
2. Type the code of one computer on the other. It works once, for 10 minutes.
3. Check that both screens show the same number, then accept on each of them.

Your computers then share one name. To see, start or stop a card from another computer, allow it first on the computer that owns the card: it then appears in tab **01**. **Stop all remote access** closes every link at once.

## 6. Update

Click **Updates** at the bottom of the window. Select the components, download them, then choose **Restart and install**. Your wallet is kept.

Please stay on the latest version: an older one may stop following the chain when a rule changes.

## 7. Known limits

- **No mining on the processor.** Only the graphics cards listed above can mine.
- **One Horizon for each computer that mines.** Install it on each of them, then link them: see section 5.
- AMD and Intel cards, and NVIDIA cards older than the RTX 30 series, are not supported.

## 8. Report a problem

1. Open **05 DIAGNOSTICS** > **Advanced tools** and press **Save ZIP**. You do not need to record first.
2. Post the file on [Discord](https://discord.gg/qZ2DerDMXQ) with your system, your card and the time of the problem.

The ZIP leaves out wallet files, keys and chat messages, and hides names and IP addresses. Never send a wallet file, a private key or a password.

To build Horizon yourself, see [BUILDING.md](BUILDING.md).
