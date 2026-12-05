# Horizon Gold testnet tester guide

Download the complete Gold testnet build for your operating system from [Horizon releases](https://github.com/wizz13150/prime-gap-network/releases/tag/horizon-gold-testnet-42cb3b161536136a-components), then extract the complete folder.

- On Windows, launch `PGN-Horizon/PGN-Horizon.exe`.
- On Ubuntu, run `./launch-horizon.sh` from the extracted `PGN-Horizon` folder. To compile from source, follow [BUILDING.md](BUILDING.md).

Do not launch a component-update ZIP as the application. Older alpha packages use an older testnet epoch.

1. With no wallet configured, Horizon selects Wallet and opens Wallet management automatically. Create a new testnet wallet or open an existing Core data folder there. Existing configured wallets reopen normally.
2. Choose **Full Node** to synchronize and validate the Gold chain, or **Light Miner** to use the configured Gold gateway without local chain synchronization. The two roles use the same mining and audit rules.
3. Choose your public profile name. Mining and audit work require no manual admission or diagnostic recording. Core checks the signatures and submitted work automatically. Never share wallet files or credentials.
4. Turn a local GPU ON. Observe the current work role, search progress, report state and audits. The Mining history counts discoveries observed by your client. The chain explorer counts accepted Gold blocks. Network Work shows reports awaiting audits and the number of audit slots they represent. The Wallet shows available and immature balances separately.
5. For feedback, start Diagnostics recording, reproduce the issue, stop and Save ZIP. Record GPU performance while computation is running. Include OS/driver, device, displayed versions and approximate event time. Diagnostics remain local until you send them.
6. For scientific data, use Number Lens → Native GPU observations → Export results (CSV). The archive preserves exact endpoints, gap sizes, counts and provenance. Its manifest identifies historical data that was not retained.

Updates are optional and authenticated. Choose components or the complete update and confirm application. Horizon drains its own workers and restarts the affected application when necessary; wallet data remains outside component payloads.

CPU/Huge pages and additional hardware remain wider qualification work. On Windows the account needs Lock pages in memory before a newly signed-in worker can use large pages. Running as administrator alone does not grant a missing account right. The card turns green only for actual confirmed large-page allocations. This preview has no one-click account-right setup assistant.

This testnet uses tPGN. Audit assignment and execution happen off chain. Validated Gold blocks carry the data Core uses to check the chain during synchronization. The leaderboard displays Gold and rosette claims recorded in accepted blocks.

Never send wallet.dat, private keys, authentication cookies, private audit answers or entire work folders as an ordinary diagnostic report. The coordinator can observe accepted network reports and peer protocol behavior, not remotely control a tester's computer.

## Mining and startup status

CPU mining may stay OFF while GPU mining is ON. Recording Diagnostics is optional and is never a prerequisite for starting either device. The network may allocate audit service before a new search ticket; audit computation is real GPU work in the same resident worker. Follow the device role and progress rather than the “Records to submit” comparison area, whose waiting message concerns external record checking.

One connected peer can be enough for synchronization; the peer count is not a count of other miners. The current packages require no manual miner approval. Use the delivered Core component so native work validation matches the current testnet rules. Normal updates retain existing chain history and wallet data.

If a device returns from Starting to OFF, copy the status text and export a diagnostic ZIP. The current process diagnostics retain bounded launch failures, stderr and exit information from before recording started; do not send wallet files, private keys or authentication cookies. Physical SM120 startup remains subject to the tester's actual result.

## Authenticated updater recovery

In the updater SDK environment from `docs/BUILDING.md`, run `python -I tests/test_update_fetch_recovery.py` and `python -I tests/test_authenticated_updates.py`. These suites require the updater dependencies and are separate from the default CTest set. They exercise temporary HTTP failure recovery, partial-body rejection, preserved 404 handling, and authoritative TUF length/hash checks after a retry. A successful metadata check or preparation is not an installation test.
