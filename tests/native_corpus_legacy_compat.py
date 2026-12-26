"""Compile the old peer's actual VERSION and wire checks for the extra corpus and the device lane, without running a node."""

import argparse
import os
from pathlib import Path
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
CORE = Path("wallet/riecoin-core-upstream-v2606/src")
OLD = "a2742802f990fcbc5fcaa5ada7bc88556d682c9e"


def old_source(filename):
    return subprocess.check_output(
        ["git", "show", f"{OLD}:{(CORE / filename).as_posix()}"],
        cwd=ROOT, encoding="utf-8",
    )


def block(source, marker):
    start = source.index(marker)
    brace = source.index("{", start)
    depth = 1
    while depth:
        brace += 1
        depth += (source[brace] == "{") - (source[brace] == "}")
    return source[start:brace + 1]


def fixture():
    old_header = old_source("protocol.h")
    old_protocol = old_source("protocol.cpp")
    old_net = old_source("net.cpp")
    old_peer = old_source("net_processing.cpp")
    current = (ROOT / CORE / "protocol.h").read_text(encoding="utf-8")
    current_net = (ROOT / CORE / "net.cpp").read_text(encoding="utf-8")
    old_version = old_peer[old_peer.index("vRecv >> nVersion"):]
    assert "Using<CustomUintFormatter<8>>(nServices)" in old_version
    assert "pfrom.ExpectServicesFromConn() && !HasAllDesirableServiceFlags(nServices)" in old_version
    fallback = old_peer[old_peer.index("// Ignore unknown message types for extensibility"):]
    assert fallback.splitlines()[1].lstrip().startswith("LogDebug(")
    assert fallback.splitlines()[2].strip() == "return;"
    assert fallback.splitlines()[3] == "}"
    assert '"pgncorpus"' not in old_header + old_net + old_peer

    consensus_diff = subprocess.check_output(
        ["git", "diff", "--name-only", "HEAD", "--", *[
            str(CORE / part) for part in ("consensus", "kernel", "validation.cpp", "chainparams.cpp")
        ]], cwd=ROOT, encoding="utf-8",
    )
    assert not consensus_diff, consensus_diff

    return "\n".join((
        PREAMBLE,
        block(old_header, "namespace NetMsgType"),
        block(old_net, "const std::array<std::string, 33> V2_MESSAGE_IDS") + ";",
        block(current, "enum ServiceFlags") + ";",
        block(current, "constexpr bool CanUsePgnCorpus"),
        block(old_protocol, "std::string CMessageHeader::GetMessageType"),
        block(old_protocol, "bool CMessageHeader::IsMessageTypeValid"),
        block(old_net, "std::optional<std::string> V2Transport::GetMessageType"),
        block(old_peer, "bool PeerManagerImpl::HasAllDesirableServiceFlags"),
        block(old_peer, "ServiceFlags PeerManagerImpl::GetDesirableServiceFlags"),
        "namespace NetMsgType { " + block(current, "inline constexpr const char* PGNCORPUS") + "; }",
        block(current_net, "bool CConnman::TryPushPgnBackground"),
        TEST,
    ))


PREAMBLE = r"""
#include <pgn/corpus_transport.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <tuple>

class CMessageHeader {
public:
    static constexpr std::size_t MESSAGE_TYPE_SIZE = 12;
    std::string GetMessageType() const;
    bool IsMessageTypeValid() const;
    char m_msg_type[MESSAGE_TYPE_SIZE]{};
};

class V2Transport {
public:
    static std::optional<std::string> GetMessageType(std::span<const uint8_t>&) noexcept;
};

enum ServiceFlags : uint64_t;
class PeerManagerImpl {
public:
    explicit PeerManagerImpl(int block_depth) : m_depth(block_depth) {}
    bool HasAllDesirableServiceFlags(ServiceFlags) const;
    ServiceFlags GetDesirableServiceFlags(ServiceFlags) const;
    unsigned int ApproximateBestBlockDepth() const { return m_depth; }
private:
    int m_depth;
};
static constexpr unsigned int NODE_NETWORK_LIMITED_ALLOW_CONN_BLOCKS = 144;

#define TRY_LOCK(mutex, lock) std::unique_lock lock{mutex, std::try_to_lock}
struct CSerializedNetMsg {
    std::string m_type;
    std::vector<unsigned char> data;
};
struct TestWire {
    std::vector<unsigned char> in_flight;
    bool ready{true};
    auto GetBytesToSend(bool) { return std::tuple{std::span{in_flight}, false, std::string_view{}}; }
    bool SetMessageToSend(CSerializedNetMsg& msg)
    {
        if (!ready) return false;
        in_flight = std::move(msg.data);
        return true;
    }
};
struct CNode {
    std::mutex cs_vSend;
    bool fPauseSend{false};
    bool fDisconnect{false};
    std::vector<int> vSendMsg;
    TestWire* m_transport;
};
struct CConnman {
    std::size_t nSendBufferMaxSize{1048576};
    bool TryPushPgnBackground(CNode& node, const char* type_name, std::vector<unsigned char>& payload);
};
"""


TEST = r"""
int main()
{
    constexpr uint64_t role_mask = NODE_PGN_CORPUS | NODE_PGN_CORPUS_MINER;
    static_assert(role_mask == ((1ULL << 28) | (1ULL << 29)));
    static_assert(NODE_PGN_DEVICE == (1ULL << 27));
    for (const std::string command : {"pgncorpus", "pgndevice"}) {
    assert(std::ranges::find(V2_MESSAGE_IDS, command) == V2_MESSAGE_IDS.end());

    CMessageHeader header;
    std::ranges::copy(command, header.m_msg_type);
    assert(header.IsMessageTypeValid());
    assert(header.GetMessageType() == command);
    std::array<uint8_t, 1 + CMessageHeader::MESSAGE_TYPE_SIZE + 1> packet{};
    std::ranges::copy(command, packet.begin() + 1);
    packet.back() = 42;
    std::span<const uint8_t> view{packet};
    assert(V2Transport::GetMessageType(view) == command);
    assert(view.size() == 1 && view.front() == 42);
    }

    const std::array old_bits{NODE_NETWORK, NODE_BLOOM, NODE_WITNESS,
        NODE_COMPACT_FILTERS, NODE_NETWORK_LIMITED, NODE_P2P_V2};
    for (const int depth : {0, 144, 200}) {
        const PeerManagerImpl old_peer{depth};
        for (size_t flags = 0; flags < (1 << old_bits.size()); ++flags) {
            uint64_t base{0};
            for (size_t idx = 0; idx < old_bits.size(); ++idx) {
                if (flags & (1 << idx)) base |= old_bits[idx];
            }
            for (const auto role : {NODE_PGN_DEVICE, NODE_PGN_CORPUS, NODE_PGN_CORPUS_MINER, NODE_PGN_CORPUS_LIVE,
                                    ServiceFlags(NODE_PGN_CORPUS | NODE_PGN_CORPUS_LIVE)}) {
                const auto services = ServiceFlags(base | role);
                assert(old_peer.HasAllDesirableServiceFlags(services) ==
                       old_peer.HasAllDesirableServiceFlags(ServiceFlags(base)));
                assert(!CanUsePgnCorpus(services, ServiceFlags(base)));
                assert(!CanUsePgnCorpus(ServiceFlags(base), services));
            }
        }
    }
    assert(CanUsePgnCorpus(NODE_PGN_CORPUS, NODE_PGN_CORPUS));
    assert(CanUsePgnCorpus(NODE_PGN_CORPUS, NODE_PGN_CORPUS_MINER));
    assert(CanUsePgnCorpus(NODE_PGN_CORPUS_MINER, NODE_PGN_CORPUS));
    assert(!CanUsePgnCorpus(NODE_PGN_CORPUS_MINER, NODE_PGN_CORPUS_MINER));

    using pgn::corpus::Role;
    pgn::corpus::Transport off{Role::Disabled}, on{Role::Repository};
    off.Connect(2, Role::Repository, true, false);
    on.Connect(1, Role::Disabled, true, true);
    assert(!off.HasOutbound() && !on.HasOutbound());
    assert(!off.Queue(2, "off") && !on.Queue(1, "off"));
    const auto to_on = [&](const auto& frame) {
        assert(frame.size() == 2 && frame[0] == 0);
        on.Receive(1, reinterpret_cast<const char*>(frame.data()), frame.size());
        return true;
    };
    assert(off.SetRepository(true));
    assert(off.HasOutbound() && on.PeerRole(1) == Role::Disabled);
    off.Drain(2, to_on);
    assert(on.PeerRole(1) == Role::Repository && !off.HasOutbound());
    assert(on.Queue(1, "verified list"));
    assert(off.Queue(2, "verified centile"));
    off.Receive(2, "verified centile", 16);
    assert(off.SetRepository(false));
    assert(!off.Poll() && !off.Queue(2, "off"));
    std::this_thread::sleep_for(pgn::corpus::SEND_INTERVAL);
    off.Drain(2, to_on);
    assert(!off.HasOutbound() && !on.HasOutbound());
    assert(on.PeerRole(1) == Role::Disabled && !on.Queue(1, "off"));
    assert(off.SetRepository(true));
    std::this_thread::sleep_for(pgn::corpus::SEND_INTERVAL);
    off.Drain(2, to_on);
    assert(on.PeerRole(1) == Role::Repository && on.Queue(1, "resumed"));
    std::cout << "PASS: two existing Corpus peers disabled, enabled, disabled and enabled again without reconnecting\n";

    pgn::corpus::Transport transport;
    assert(!transport.Queue(1, "old peer"));
    transport.Receive(1, "old peer", 8);
    assert(!transport.Poll());
    for (int id = 1; id <= 5; ++id) transport.Connect(id);
    assert(!transport.Queue(1, std::string(pgn::corpus::MAX_PAYLOAD + 1, 'x')));
    for (int id = 1; id <= 4; ++id) {
        for (size_t k = 0; k < pgn::corpus::MAX_PENDING_PER_PEER; ++k) {
            assert(transport.Queue(id, "payload"));
            transport.Receive(id, "payload", 7);
        }
        assert(!transport.Queue(id, "peer limit"));
    }
    assert(!transport.Queue(5, "global limit"));
    transport.Receive(5, "global limit", 12);
    transport.Forget(4);
    for (int id = 1; id <= 3; ++id) {
        for (size_t k = 0; k < pgn::corpus::MAX_PENDING_PER_PEER; ++k) {
            const auto payload = transport.Poll();
            assert(payload && payload->peer == id && payload->payload == "payload");
        }
    }
    assert(!transport.Poll());
    int emitted{0};
    transport.Drain(1, [](auto&) { return false; });
    const auto emit = [&](auto& payload) {
        assert(std::string(payload.begin(), payload.end()) == "payload");
        ++emitted;
        return true;
    };
    transport.Drain(1, emit);
    transport.Drain(2, emit);
    assert(emitted == 1);
    std::this_thread::sleep_for(pgn::corpus::SEND_INTERVAL);
    transport.Drain(4, emit);
    transport.Drain(2, emit);
    assert(emitted == 2);
    TestWire wire;
    CNode node{{}, false, false, {}, &wire};
    CConnman conn;
    std::vector<unsigned char> extra(pgn::corpus::MAX_PAYLOAD, 42);
    node.vSendMsg.push_back(1);
    assert(!conn.TryPushPgnBackground(node, NetMsgType::PGNCORPUS, extra) && wire.in_flight.empty());
    constexpr int loops{100000};
    const auto sample = [&](bool active) {
        const auto start = std::chrono::steady_clock::now();
        std::atomic<int> ordinary_count{0};
        for (int i = 0; i < loops; ++i) {
            ordinary_count.fetch_add(node.vSendMsg.front(), std::memory_order_relaxed);
            if (active) transport.Drain(1, [&](auto& data) { return conn.TryPushPgnBackground(node, NetMsgType::PGNCORPUS, data); });
        }
        assert(ordinary_count == loops);
        return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / loops;
    };
    std::array<double, 5> controls{}, occupied{};
    for (size_t sample_idx = 0; sample_idx < controls.size(); ++sample_idx) {
        controls[sample_idx] = sample(false);
        occupied[sample_idx] = sample(true);
    }
    std::ranges::sort(controls);
    std::ranges::sort(occupied);
    std::cout << "Isolated native admission CPU (ns/iteration, 5 x 100000 median): "
              << controls[2] << " ordinary, " << occupied[2] << " with Corpus queued, "
              << occupied[2] - controls[2] << " added\n";
    assert(wire.in_flight.empty());
    node.vSendMsg.clear();
    wire.ready = false;
    assert(!conn.TryPushPgnBackground(node, NetMsgType::PGNCORPUS, extra) && extra.size() == pgn::corpus::MAX_PAYLOAD);
    wire.ready = true;
    assert(conn.TryPushPgnBackground(node, NetMsgType::PGNCORPUS, extra) && extra.empty());
    assert(wire.in_flight.size() == pgn::corpus::MAX_PAYLOAD);
    extra.push_back(1);
    assert(!conn.TryPushPgnBackground(node, NetMsgType::PGNCORPUS, extra) && extra.size() == 1);
    std::cout << "PASS: old service checks (768 permutations), old V1 and V2 command decoding, and bounded new queues\n";
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default=os.environ.get("CXX", "g++"))
    args = parser.parse_args()
    env = os.environ.copy()
    cxx_dir = str(Path(args.cxx).parent)
    env["PATH"] = cxx_dir + os.pathsep + env["PATH"]
    with tempfile.TemporaryDirectory(prefix="pgn-corpus-compat-") as temp:
        src = Path(temp, "legacy.cpp")
        exe = Path(temp, "legacy.exe" if os.name == "nt" else "legacy")
        src.write_text(fixture(), encoding="utf-8")
        subprocess.run([
            args.cxx, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / CORE),
            str(src), "-o", str(exe),
        ], cwd=ROOT, env=env, check=True)
        subprocess.run([str(exe)], cwd=ROOT, env=env, check=True)


if __name__ == "__main__":
    main()
