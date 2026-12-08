// Copyright (c) 2026 The PGN developers. MIT.
// First-contact addresses compiled into the Core ("fixed seeds") for the PGN testnet.
//
// What they are for: a node tries them only when its address book is empty (first
// start, or a lost peers.dat). Once it has met one live node, it learns the others
// from it. They are ordinary nodes with no special rights; every node keeps the same
// rules. Horizon still gives its own first-contact list with -addnode.
//
// What an entry must be (plan 81, section 11):
//   - a plain IPv4 or IPv6 address and the PGN testnet P2P port, reachable from the
//     internet without any tunnel (the Core speaks raw P2P here: no host name, no TLS);
//   - a node on the Core of the release, restarted automatically, with 3 peers or more;
//   - on different machines, owners and networks (a different /16 for each IPv4).
// The list is redone for each release and every entry is checked before the release.
//
// Format: BIP155 records, as written by contrib/seeds/generate-seeds.py.
//   IPv4: 0x01,0x04, the 4 address bytes, then the port as 2 bytes, high byte first.
//   Example only (192.0.2.1 is a documentation address, never a real node), port 31569:
//     0x01,0x04, 0xc0,0x00,0x02,0x01, 0x7b,0x51,
//
// The Riecoin testnet list (chainparamsseeds.h, port 28333) is never used by PGN: the
// PGN parameters start from an empty list and take only this one.
#pragma once
#include <cstdint>
#include <vector>

namespace pgn::core {
inline std::vector<uint8_t> PgnTestnetFirstContactSeeds()
{
    // The project's home connection: a fixed public IPv4 whose box forwards TCP 31569 to the
    // machine that runs the node, whichever it is. More entries come as other people run
    // reachable nodes (different machines, owners and networks).
    return {
        0x01,0x04, 0x52,0x42,0xcb,0xa9, 0x7b,0x51, // 82.66.203.169:31569
    };
}
} // namespace pgn::core
