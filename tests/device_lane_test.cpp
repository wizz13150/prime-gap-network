// The queue of the device lane: what it accepts, what it drops, and that it never waits.
#include "pgn/device_lane.h"

#include <cstdio>
#include <cstdlib>
#include <thread>

using namespace std::chrono_literals;
using pgn::device::Lane;

static void check(bool ok, const char* what)
{
    if (!ok) { std::printf("FAIL %s\n", what); std::exit(1); }
}
static std::string frame(char kind, std::size_t body, char sequence = 0)
{
    std::string out(22, '\0');
    out[0] = 1;
    out[1] = kind;
    out[21] = sequence;
    return out + std::string(body, 'x');
}

int main()
{
    using pgn::device::ValidFrame;
    for (const char kind : {1, 4, 6}) check(ValidFrame(frame(kind, 0)) && !ValidFrame(frame(kind, 1)) && !ValidFrame(frame(kind, 0, 1)), "no body");
    for (const char kind : {2, 3}) check(ValidFrame(frame(kind, 16)) && !ValidFrame(frame(kind, 15)), "one tag");
    check(ValidFrame(frame(5, 4096, 9)) && !ValidFrame(frame(5, 4097)) && !ValidFrame(frame(5, 0)) && !ValidFrame(frame(7, 0)) && !ValidFrame(""), "data");

    Lane lane;
    const auto now = Lane::Clock::now();
    check(!lane.Queue(1, frame(1, 0)), "nobody there");
    lane.Receive(1, frame(1, 0), now);
    check(!lane.Poll(), "a peer that does not offer the lane says nothing");
    lane.Connect(1);
    lane.Connect(2);
    int kept{0};
    for (int i = 0; i < 40; ++i) kept += lane.Queue(1, frame(5, 4096));
    check(kept == 32 && lane.HasOutbound() && lane.Queue(2, frame(1, 0)), "one peer never fills the queue of another");
    int sent{0};
    const auto send = [&](auto&) { ++sent; return true; };
    for (int i = 0; i < 10; ++i) lane.Drain(1, send, now + 1ms * i);
    check(sent == 1, "a frame every ten milliseconds");
    lane.Drain(1, send, now + 10ms);
    check(sent == 2, "then the next");
    lane.Drain(1, [](auto&) { return false; }, now + 30ms);
    lane.Drain(1, send, now + 30ms);
    check(sent == 3, "a refused send keeps its frame");
    for (int i = 0; i < 400; ++i) lane.Receive(1, frame(5, 1), now);
    int read{0};
    while (lane.Poll()) ++read;
    check(read == 32, "a burst is bounded");
    lane.Receive(1, frame(5, 1), now + 14ms);
    check(!lane.Poll(), "the pace holds after a burst");
    lane.Receive(1, frame(5, 1), now + 16ms);
    lane.Receive(2, frame(1, 0), now + 16ms);
    lane.Forget(1);
    const auto last = lane.Poll();
    check(last && last->peer == 2 && !lane.Poll() && lane.HasOutbound(), "a peer that left leaves nothing");
    lane.Forget(2);
    check(!lane.HasOutbound() && !lane.Queue(2, frame(1, 0)), "nothing left to send");

    for (int peer = 10; peer < 19; ++peer) lane.Connect(peer);
    for (int i = 0; i < 9 * 32; ++i) lane.Queue(10 + i / 32, frame(5, 1), now);
    check(!lane.Queue(18, frame(1, 0), now + 15s), "eight neighbours that stopped reading fill the queue");
    check(lane.Queue(18, frame(1, 0), now + 16s), "for the life of a circuit, not longer");
    for (int peer = 10; peer < 19; ++peer) lane.Forget(peer);

    // Two threads: the network one gives up rather than wait.
    lane.Connect(3);
    std::atomic_bool stop{false};
    std::jthread other([&] { while (!stop) { lane.Queue(3, frame(1, 0)); lane.Poll(); } });
    auto worst = 0ns;
    for (int i = 0; i < 20000; ++i) {
        const auto began = Lane::Clock::now();
        lane.Receive(3, frame(1, 0));
        lane.Drain(3, send);
        worst = std::max(worst, std::chrono::duration_cast<std::chrono::nanoseconds>(Lane::Clock::now() - began));
    }
    stop = true;
    std::printf("PASS device-lane, longest turn %.3f ms\n", double(worst.count()) / 1e6);
}
