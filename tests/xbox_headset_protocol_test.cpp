// Xbox Wireless Headset parsing: GameInput battery states and XboxGIP messages (capture of
// ferloom/Wireless-Device-Battery-Monitor #721).
#include "../src/drivers/xbox_headset_protocol.h"
#include <cassert>
#include <cstdio>

using namespace xbox_headset;

static std::vector<uint8_t> Message(uint8_t command, std::vector<uint8_t> payload) {
    std::vector<uint8_t> m = { 0x7E, 0xED, 0x82, 0xF6, 0xC7, 0x4F, 0, 0, command, 0x20, 1, 0, (uint8_t)payload.size(), 0, 0, 0, 0, 0, 0, 0 };
    m.insert(m.end(), payload.begin(), payload.end());
    return m;
}

int main() {
    auto b = [](float remaining, float full, int status) { Battery x; x.remaining = remaining; x.full = full; x.status = status; return x; };
    int p = -1; bool c = false;
    assert(Level(b(620, 1000, 1), p, c) && p == 62 && !c);
    assert(Level(b(1000, 1000, 3), p, c) && p == 100 && c);
    assert(!Level(b(0, 0, 1), p, c));
    assert(!Level(b(500, 1000, 0), p, c));   // no battery
    assert(!Level(b(500, 1000, -1), p, c));  // unknown
    assert(!Level(b(2000, 1000, 1), p, c));  // more than full

    const uint64_t id = 0x4FC7F682ED7EULL;
    auto a = Message(2, { 0x7E, 0xED, 0x82, 0xF6, 0xC7, 0x4F, 0, 0, 0x5E, 0x04, 0x17, 0x0B });
    GipMessage m = ParseGip(a.data(), a.size());
    assert(m.kind == GipMessage::Announce && m.id == id && m.vid == kVid && m.pid == kHeadset);
    auto s = Message(3, { 0x87, 0, 0, 0 });
    m = ParseGip(s.data(), s.size());
    assert(m.kind == GipMessage::Status && m.id == id && m.known && m.percent == 100);
    s = Message(3, { 0x80, 0, 0, 0 });  // connected, no battery type
    m = ParseGip(s.data(), s.size());
    assert(m.kind == GipMessage::Status && !m.known);
    s = Message(3, { 0x07, 0, 0, 0 });  // not connected
    m = ParseGip(s.data(), s.size());
    assert(m.kind == GipMessage::Status && !m.known);
    s = Message(3, {});
    assert(ParseGip(s.data(), s.size()).kind == GipMessage::None);
    uint8_t shortMsg[12] = {};
    assert(ParseGip(shortMsg, sizeof shortMsg).kind == GipMessage::None);
    std::puts("Xbox headset protocol tests passed");
}
