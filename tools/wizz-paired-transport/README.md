# WIZZ paired transport

`pgn-paired-transport.exe` lets Horizon on ALEX drive the light miner on WIZZ over a pinned SSH session (paramiko), without OpenSSH on ALEX. It is test-network tooling for the two project machines, not shipped to testers.

- `livre.py`: the version delivered by Codex (6 Dec 2026).
- `preparer.py`: turns `livre.py` into `pgn-paired-transport.py` (miner folder `peer-continuity/mineur`, no version lock, restart after a PID reuse, log rollover).
- `pgn-paired-transport.py`: the v2 in service since 7 Dec 2026, 11:07. It leaves through `os._exit` after flushing its output: leaving through the interpreter shutdown with a daemon thread still reading stdin made Windows report a crash (0xC0000005) after every lost link. No crash since (flight journal, checked 7 Dec 21:04).
- `pgn-paired-transport.spec`: PyInstaller one-file build. The executable built from it on 7 Dec has sha256 `383e857e3150d354…`.
