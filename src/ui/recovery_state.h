#pragma once

#include <bitset>
#include <chrono>
#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace pgn::ui {

using RecoveryTicketId = std::uint64_t;

struct RecoveryReportKey {
    RecoveryTicketId number{};
    std::string report;
    RecoveryReportKey() = default;
    RecoveryReportKey(RecoveryTicketId number, std::string report = {})
        : number(number), report(std::move(report)) {}
    auto operator<=>(const RecoveryReportKey&) const = default;
};

using RecoveryHundredths = std::bitset<100>;

enum class RecoverySource { Available, Requested, Receiving, NoKnownSource };

struct RecoveryTicket {
    RecoveryReportKey id;
    std::optional<bool> local; // True only when the complete, verified list is on disk.
    std::optional<RecoverySource> source;
    std::string sourceName;
    std::optional<RecoveryHundredths> verified;
    RecoveryHundredths conflicts;
    RecoveryHundredths unavailable;
    std::optional<std::chrono::sys_days> auditDate;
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
    RecoveryReportKey ticket;
    std::optional<unsigned> saved;    // Number of verified and committed hundredths.
    std::optional<unsigned> current;  // Current hundredth, 1 to 100.
    std::optional<RecoveryStep> step;
    std::optional<std::string> expected;
    std::optional<std::string> calculated;
    std::optional<RecoveryHundredths> verified;
    std::string status;
    bool operator==(const RecoveryWork&) const = default;
};

// An observed transfer with a known destination in the band, including outgoing sharing.
// The serial identifies the event, and is stable when a snapshot is read again.
struct RecoveryTransfer {
    std::uint64_t serial{};
    std::string peer;
    RecoveryReportKey ticket;
    bool outgoing{};
    bool operator==(const RecoveryTransfer&) const = default;
};

struct RecoveryDevice {
    std::string id;
    std::string name;
    bool idle{}; // Otherwise it mines: Start takes it at once, then mining goes on.
    std::optional<std::chrono::milliseconds> hundredthTime;
    bool elsewhere{}; // On a linked computer: it rebuilds every list it lacks, and this node receives them.
    bool operator==(const RecoveryDevice&) const = default;
};

struct RecoveryState {
    // Absent means unread. An empty vector is a known empty chain. In chain order.
    std::optional<std::vector<RecoveryTicket>> tickets;
    std::optional<std::vector<RecoveryPeer>> peers;
    std::optional<RecoveryPhase> phase;
    std::optional<RecoveryWork> work;
    std::optional<std::chrono::milliseconds> measuredHundredthTime;
    std::optional<std::uint64_t> freeBytes;
    std::vector<RecoveryTransfer> transfers; // Observed events, with increasing serials across readings.
    std::string refreshStep; // Empty while no refresh is in progress.
    std::uint64_t ownLists{}; // Tickets of this computer's miner whose lists are still to be read.
    std::string status;
    bool canStart{true};
    std::string workStatus;
    std::vector<RecoveryDevice> devices;
    std::string activeDevice;
    bool deviceAdmissionKnown{};
    bool devicesRead{true};     // False until Horizon has looked for the graphics cards of this computer.
    std::string stoppingCard;   // The card that stops mining for Recovery. Empty: none.
    std::string cardNote;       // Why a card could not be taken. Empty: nothing to say.
    std::string refusedCommand; // The last command, when the service refused it.
    std::string startedCommand; // The last start or resume it carried out, even if its engine ended at once.
    bool operator==(const RecoveryState&) const = default;
};

enum class RecoveryScope { All, Zone, Dates, Count, Duration };

struct RecoverySelection {
    RecoveryScope scope{RecoveryScope::All};
    std::optional<RecoveryTicketId> firstTicket, lastTicket;
    std::optional<std::chrono::sys_days> firstDate, lastDate;
    std::optional<std::uint64_t> count;
    std::optional<std::chrono::seconds> duration;
    std::string device;
    bool operator==(const RecoverySelection&) const = default;
};

inline std::optional<std::chrono::milliseconds> recoveryHundredthTime(
    const RecoveryState& state, const RecoverySelection& selection)
{
    if (selection.device.empty()) return state.measuredHundredthTime;
    for (const auto& device : state.devices)
        if (device.id == selection.device) return device.hundredthTime;
    return {};
}

struct RecoveryPlan {
    // Unique scientific reports in the caller's execution plan, after source lookup.
    std::optional<std::vector<RecoveryReportKey>> tickets;
    std::optional<std::uint64_t> hundredths; // Remaining committed work, possibly a partial ticket.
    std::optional<std::uint64_t> bytes;      // The caller's estimate from measured list sizes.
    bool startWithoutEstimate{};
    bool operator==(const RecoveryPlan&) const = default;
};
}
