#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pgn::ui {

using RecoveryTicketId = std::uint64_t;

enum class RecoverySource { Available, Requested, Receiving, NoKnownSource };

struct RecoveryTicket {
    RecoveryTicketId id{};
    std::optional<bool> local; // True only when the complete, verified list is on disk.
    std::optional<RecoverySource> source;
    std::string sourceName;
    bool operator==(const RecoveryTicket&) const = default;
};

struct RecoveryIncoming {
    std::optional<std::uint64_t> lists;
    std::optional<std::uint64_t> bytes;
    bool operator==(const RecoveryIncoming&) const = default;
};

struct RecoveryPeer {
    std::string id;
    std::string name;
    std::optional<std::uint64_t> lists;
    std::optional<RecoveryIncoming> incoming;
    bool operator==(const RecoveryPeer&) const = default;
};

enum class RecoveryPhase { Idle, Running, Stopped, Resumed, Complete };
enum class RecoveryStep { Compute, Check, SaveAndShare };

struct RecoveryWork {
    RecoveryTicketId ticket{};
    std::optional<unsigned> saved;    // Contiguous hundredths verified and committed, 0 to 100.
    std::optional<unsigned> current;  // Current hundredth, 1 to 100.
    std::optional<RecoveryStep> step;
    std::optional<std::string> expected;
    std::optional<std::string> calculated;
    bool operator==(const RecoveryWork&) const = default;
};

// An observed transfer with a known destination in the band, including outgoing sharing.
// The serial identifies the event, and is stable when a snapshot is read again.
struct RecoveryTransfer {
    std::uint64_t serial{};
    std::string peer;
    RecoveryTicketId ticket{};
    bool outgoing{};
    bool operator==(const RecoveryTransfer&) const = default;
};

struct RecoveryState {
    // Absent means unread. An empty vector is a known empty chain. Unique IDs, in chain order.
    std::optional<std::vector<RecoveryTicket>> tickets;
    std::optional<std::vector<RecoveryPeer>> peers;
    std::optional<RecoveryPhase> phase;
    std::optional<RecoveryWork> work;
    std::optional<std::chrono::milliseconds> measuredHundredthTime;
    std::optional<std::uint64_t> freeBytes;
    std::vector<RecoveryTransfer> transfers; // Observed events, with increasing serials across readings.
    std::string refreshStep; // Empty while no refresh is in progress.
    bool operator==(const RecoveryState&) const = default;
};

enum class RecoveryScope { All, Zone, Dates, Count, Duration };

struct RecoverySelection {
    RecoveryScope scope{RecoveryScope::All};
    std::optional<RecoveryTicketId> firstTicket, lastTicket;
    std::optional<std::chrono::sys_days> firstDate, lastDate;
    std::optional<std::uint64_t> count;
    std::optional<std::chrono::seconds> duration;
    bool operator==(const RecoverySelection&) const = default;
};

struct RecoveryPlan {
    // Unique, known missing tickets in the caller's execution plan, after source lookup.
    std::optional<std::vector<RecoveryTicketId>> tickets;
    std::optional<std::uint64_t> hundredths; // Remaining committed work, possibly a partial ticket.
    std::optional<std::uint64_t> bytes;      // The caller's estimate from measured list sizes.
    bool operator==(const RecoveryPlan&) const = default;
};
}
