// Standalone test of the Core Work transport (pgn/work_transport.h): frame verdicts,
// strict UTF-8 payloads and the inbound peer limit (hostile-peer audit B1, I1, I5).
// Build: g++ -std=c++20 -O1 -I wallet/riecoin-core-upstream-v2606/src tests/core_work_transport_test.cpp
#include <pgn/work_transport.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace pgn::work;

static int failures{0};
static void require(bool yes, const char* what)
{
    if (!yes) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

static Wire control(unsigned char kind) { return {VERSION, kind}; }
static RequestId id(unsigned char n)
{
    RequestId value{};
    value.fill(n);
    return value;
}
static Wire offer(unsigned char n, const std::string& payload) { return Encode(false, id(n), payload); }
static Wire reply(unsigned char n, const std::string& payload) { return Encode(true, id(n), payload); }
static std::span<const unsigned char> span(const Wire& wire) { return {wire.data(), wire.size()}; }

static void negotiate(Transport& transport, PeerId peer, bool inbound)
{
    require(transport.Judge(peer, span(control(HELLO)), inbound) == Verdict::ACCEPTED, "HELLO accepted");
    require(transport.Judge(peer, span(control(ACK)), inbound) == Verdict::ACCEPTED, "ACK accepted");
}

static void utf8()
{
    const auto ok = [](std::string text) {
        return ValidUtf8({reinterpret_cast<const unsigned char*>(text.data()), text.size()});
    };
    require(ok("{\"id\":\"ab\",\"route\":\"/v1/status\"}"), "ASCII JSON is valid");
    require(ok("caf\xc3\xa9 \xe2\x82\xac \xf0\x9f\x98\x80"), "two, three and four byte forms are valid");
    require(!ok("\xc0\xaf"), "overlong two-byte form is refused");
    require(!ok("\xe0\x80\xaf"), "overlong three-byte form is refused");
    require(!ok("\xed\xa0\x80"), "UTF-16 surrogate is refused");
    require(!ok("\xf4\x90\x80\x80"), "code point above U+10FFFF is refused");
    require(!ok("\xff"), "invalid lead byte is refused");
    require(!ok("abc\xe2\x82"), "truncated sequence is refused");
    require(!ok("\xc3("), "bad continuation byte is refused");
}

static void verdicts()
{
    Transport transport;
    // Malformed control frames.
    require(transport.Judge(1, span(Wire{VERSION}), true) == Verdict::MALFORMED, "one-byte frame is malformed");
    require(transport.Judge(1, span(Wire{}), true) == Verdict::MALFORMED, "an empty frame is malformed");
    // Unknown versions and kinds are ignored, not punished: the protocol must stay extensible.
    require(transport.Judge(1, span(Wire{9, HELLO}), true) == Verdict::REFUSED, "unknown version is ignored");
    require(transport.Judge(1, span(Wire{9}), true) == Verdict::REFUSED, "unknown short version is ignored");
    require(transport.Judge(1, span(Wire{VERSION, 7}), true) == Verdict::REFUSED, "unknown kind is ignored");
    require(transport.Judge(1, span(Wire{VERSION, 7, 1, 2, 3}), true) == Verdict::REFUSED, "unknown long kind is ignored");
    require(transport.Judge(1, span(Wire{VERSION, HELLO, 0}), true) == Verdict::MALFORMED, "long HELLO is malformed");
    // ACK before HELLO: its HELLO may have found no place, so it is only refused.
    require(transport.Judge(1, span(control(ACK)), true) == Verdict::REFUSED, "ACK without a place is refused");
    negotiate(transport, 1, true);
    require(transport.Judge(1, span(control(HELLO)), true) == Verdict::MALFORMED, "a second HELLO is malformed");
    require(transport.Judge(1, span(control(ACK)), true) == Verdict::MALFORMED, "a second ACK is malformed");

    // Offers.
    require(transport.Judge(1, span(offer(1, "{}")), true) == Verdict::ACCEPTED, "a JSON offer is accepted");
    require(transport.Judge(1, span(offer(1, "{}")), true) == Verdict::REFUSED, "a duplicate offer id is refused");
    require(transport.Judge(1, span(offer(2, "{\"a\":\"\xff\"}")), true) == Verdict::MALFORMED,
            "a non UTF-8 offer is malformed");
    require(transport.Judge(1, span(Wire{VERSION, OFFER, 1, 2, 3}), true) == Verdict::MALFORMED,
            "an offer shorter than its header is malformed");
    Wire huge = offer(3, std::string(MAX_PAYLOAD + 1, 'x'));
    require(transport.Judge(1, span(huge), true) == Verdict::MALFORMED, "an oversized offer is malformed");
    // Per-peer capacity is a refusal, not a fault.
    for (unsigned char n = 10; n < 13; ++n) {
        require(transport.Judge(1, span(offer(n, "{}")), true) == Verdict::ACCEPTED, "offers up to the per-peer limit");
    }
    require(transport.Judge(1, span(offer(20, "{}")), true) == Verdict::REFUSED, "offer past the per-peer limit is refused");
    // A peer that never negotiated is refused, not punished.
    require(transport.Judge(5, span(offer(1, "{}")), true) == Verdict::REFUSED, "offer before negotiation is refused");

    // Replies: a reply with no live offer of ours is late, not hostile.
    require(transport.Judge(1, span(reply(30, "{}")), true) == Verdict::REFUSED, "an unmatched reply is refused");
    require(transport.Send(1, id(31), false, "{}"), "local offer queued");
    require(transport.Drain(1).has_value(), "local offer sent");
    require(transport.Judge(1, span(reply(31, "{\"x\":\"\xc0\xaf\"}")), true) == Verdict::MALFORMED,
            "a non UTF-8 reply is malformed");
    require(transport.Judge(1, span(reply(31, "{\"ok\":true}")), true) == Verdict::ACCEPTED, "a matching reply is accepted");

    // The old boolean entry point keeps its meaning.
    Transport legacy;
    require(legacy.Receive(9, span(control(HELLO))), "Receive accepts HELLO");
    require(!legacy.Receive(9, span(control(HELLO))), "Receive refuses a second HELLO");
}

static void drain_fairness()
{
    Transport t;
    negotiate(t, 1, false);
    negotiate(t, 2, false);
    auto queue_reply = [&](unsigned char n) {
        require(t.Judge(1, span(offer(n, "{}")), false) == Verdict::ACCEPTED, "incoming request accepted");
        auto msg = t.Poll(false);
        require(msg && msg->id == id(n), "incoming request claimed");
        require(t.Send(1, id(n), true, "{}"), "reply queued");
    };

    require(t.Send(1, id(1), false, "{}"), "offer pending before a run of replies");
    require(t.Send(2, id(2), false, "{}"), "independent peer pending");
    for (unsigned char n = 3; n < 11; ++n) {
        queue_reply(n);
        const auto expected = n == 3 ? offer(1, "{}") : reply(n - 1, "{}");
        require(t.Drain(1) == expected, "later replies cannot overtake the oldest eligible offer");
    }
    require(t.Drain(1) == reply(10, "{}"), "last reply follows");
    require(t.Drain(2) == offer(2, "{}"), "other peer unaffected");

    queue_reply(11);
    require(t.Send(1, id(12), false, "{}"), "offer behind reply");
    require(t.Send(1, id(13), false, "{}"), "second offer behind reply");
    require(t.Drain(1) == reply(11, "{}"), "later offers cannot overtake an older reply");
    require(t.Drain(1) == offer(12, "{}") && t.Drain(1) == offer(13, "{}"), "local offer order");
    require(!t.Drain(1), "already sent entries are ineligible");
    require(t.Send(2, id(14), false, "{}"), "pending before disconnect");
    t.Forget(2);
    require(!t.Drain(2), "disconnect discards queued work");
    require(t.Send(1, id(15), false, "{}"), "queued before expiry");
    require(!t.Drain(1, Clock::now() + EXCHANGE_LIFETIME), "expired work cannot be sent");
}

static void inbound_limit()
{
    Transport transport;
    for (PeerId peer = 0; peer < static_cast<PeerId>(MAX_INBOUND_PEERS); ++peer) {
        require(transport.Judge(peer, span(control(HELLO)), true) == Verdict::ACCEPTED, "inbound place");
    }
    require(transport.Judge(100, span(control(HELLO)), true) == Verdict::REFUSED, "inbound places are capped");
    // Places stay free for the peers this node chose.
    for (PeerId peer = 200; peer < 200 + static_cast<PeerId>(MAX_PEERS - MAX_INBOUND_PEERS); ++peer) {
        require(transport.Judge(peer, span(control(HELLO)), false) == Verdict::ACCEPTED, "outbound place kept free");
    }
    require(transport.Judge(300, span(control(HELLO)), false) == Verdict::REFUSED, "the table holds MAX_PEERS peers");
    // A refused HELLO leaves no trace: the same peer is not later taken for a repeat HELLO.
    require(transport.Judge(100, span(control(ACK)), true) == Verdict::REFUSED, "ACK of a refused HELLO is refused");
    // A departing inbound peer frees its place.
    transport.Forget(0);
    require(transport.Judge(101, span(control(HELLO)), true) == Verdict::ACCEPTED, "a freed inbound place is reused");
}

// Bench zero-doublon66 (22 Dec 2026): at a new block, 20 questions of Light Miners and the neighbours' own offers
// were open on one node; the next questions were dropped without a word and each miner waited 11 s for nothing.
static void full_house()
{
    Transport transport;
    for (PeerId peer = 0; peer < static_cast<PeerId>(MAX_PEERS); ++peer) negotiate(transport, peer, peer < static_cast<PeerId>(MAX_INBOUND_PEERS));
    for (unsigned char n = 1; n <= MAX_PER_PEER; ++n) {
        for (PeerId peer = 0; peer < static_cast<PeerId>(MAX_PEERS); ++peer) {
            require(transport.Judge(peer, span(offer(n, "{}")), true) == Verdict::ACCEPTED, "every peer keeps its own questions, whatever the others ask");
            require(transport.Send(peer, id(n), false, "{}"), "and this node can ask every peer");
        }
    }
    require(transport.Judge(0, span(offer(9, "{}")), true) == Verdict::REFUSED, "one peer never has more than its own");
    require(!transport.Send(0, id(9), false, "{}"), "nor does this node ask it more");
}

int main()
{
    utf8();
    verdicts();
    drain_fairness();
    inbound_limit();
    full_house();
    if (failures) {
        std::printf("%d failure(s)\n", failures);
        return 1;
    }
    std::printf("PASS core work transport: verdicts, strict UTF-8, inbound limit\n");
    return 0;
}
