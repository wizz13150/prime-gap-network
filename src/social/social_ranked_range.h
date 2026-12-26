#pragma once
#include <QString>
#include <cmath>
namespace pgn::social {
// One range of the "Record ranges" ranking (Robert, 12 Dec 2026): what its rosettes are worth, Gold 8, Silver 4,
// Bronze 2, Rust 1. Read from the blocks of a full node.
struct RankedRange {
    QString request,ticketNumber,owner; // owner: the signing script, hex
    QString start,end;                  // decimal, empty until the report settles
    qint64 time{};                      // block time of its first reward
    int points{},counts[4]{};           // Gold, Silver, Bronze, Rust
    int quadrigantium{};                // Quadrigantium rosettes (merit 40), counted apart as in the miners' table
    qint64 targetQ16{-1};               // the Gold merit target its report was judged by, x 65536; -1: not known
    double merit{std::nan("")};         // its best rosette
    quint64 gap{};                      // the length of that gap
};
}
