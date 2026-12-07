# Interrupted Windows updates

Updates are optional. A prepared component selection is authenticated before
Horizon drains its owned workers and Core. Code is installed in immutable
cohorts; wallets, chain databases and scientific results keep their folders.

An unresolved transaction blocks another installation. The Software updates
window then offers **Retry update**. Recovery verifies both complete
code inventories, the original network/genesis and the exact owned process
identities. It restores only the recorded bounded application profiles, never
wallet or chain files. A reused process ID is not ownership.

Recovery is offline: it does not depend on downloading another release. The
previous cohort is selected only after its native UI and configured Core
confirm startup health. Repeating a completed recovery does not restart it
again. Unverifiable or foreign state is retained for diagnosis rather than
overwritten or forcibly terminated.

Qualification includes a real Windows interruption after the verified graceful
shutdown of UI/Core and before profile rebinding. Recovery preserved the same
wallet, chain tip, balances, three device cards and disabled mining settings.
This is evidence for that interruption boundary, not certification of every
possible power-loss boundary or an external public HTTPS update deployment.

Unchanged files can share backing storage between verified immutable cohorts
inside the installation store. An unpacked application or staging cache is
always copied independently. Unsupported hardlinks fall back to a fully
admitted independent copy. Complete inventories are verified either way.
The store charges shared file identities once, up to 1 GiB of unique file
content and 16,384 directory entries. It retains previous versions; reaching
the budget refuses further allocation without deleting active or old code.

## Restart and install uses the download the user saw

The preparation keeps the signed timestamp, snapshot and targets metadata and
the signed catalogue it was verified with (`prepared/<context>.release.json`).
**Restart and install** checks them again offline (signatures, root chain,
expiry, catalogue length and hash) and installs that exact cohort, without the
network. A newer release published meanwhile is never installed instead; the
next check offers it. If the kept files are gone or expired, the helper checks
online and stops with "A newer update was published after your download" when
the published release differs from the one shown.

## Downloads continue where they stopped

An interrupted package download stays as `.partial-<sha256>` and continues on
the next attempt, also after a restart. Nothing is used before the complete
file matches its signed length and SHA-256; a damaged kept beginning is fetched
again once. Selected files received by range stay as `.member-<sha256>` until
the preparation succeeds. Kept bytes are pinned only while they belong to the
current release. Range downloads have no total time limit: a request that
receives nothing for 30 seconds is retried, and the helper stops after ten
minutes without progress. Closing the window during a download asks whether
to keep downloading in the background or to stop.

## Restore previous version

After an update committed, the window offers **Restore previous version** while
the kept previous cohort is inside the installation store. It uses the same
drain, start-and-verify and restore path as an installation, offline. The kept
cohort's complete inventory must match the digest recorded at commit. The
anti-rollback sequence floor is not lowered, and the newer cohort becomes the
kept one, so the user can switch back.

Not covered: the first update from an unpacked folder (that folder is not
owned by the updater, so it is not offered), and the startup health check does
not yet prove that a GPU engine can mine; it proves that the UI and Core start.
