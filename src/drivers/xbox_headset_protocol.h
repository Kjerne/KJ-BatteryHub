#pragma once
// Parsing for the Xbox Wireless Headset (xbox_headset.cpp), kept free of Windows calls so it can be tested.
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace xbox_headset {

constexpr uint16_t kVid = 0x045E;
constexpr uint16_t kHeadset = 0x0B17;

// GameInputBatteryState (GameInput.h v0).
struct Battery {
    float chargeRate = 0;
    float maxChargeRate = 0;
    float remaining = 0;
    float full = 0;
    int32_t status = -1;  // -1 unknown, 0 not present, 1 discharging, 2 idle, 3 charging
};
static_assert(sizeof(Battery) == 20, "GameInputBatteryState layout");

// Percent and charging from a battery state that reports a level; false when it reports none.
inline bool Level(const Battery& b, int& percent, bool& charging) {
    if (b.status < 1 || b.status > 3 || std::isnan(b.full) || std::isnan(b.remaining) || b.full <= 0 ||
        b.remaining < 0 || b.remaining > b.full * 1.01f)
        return false;
    int p = (int)std::lround(b.remaining / b.full * 100.0f);
    percent = p < 0 ? 0 : p > 100 ? 100 : p;
    charging = b.status == 3;
    return true;
}

// One message read from \\.\XboxGIP: a 20-byte header (device id u64 at 0, command at 8), then the GIP payload.
struct GipMessage {
    enum Kind { None, Announce, Status } kind = None;
    uint64_t id = 0;
    uint16_t vid = 0, pid = 0;  // Announce
    bool known = false;         // Status: a battery level is reported
    int percent = -1;           // Status: coarse level as a percent
    const wchar_t* levelText = L"";
};

constexpr size_t kGipHeader = 20;

// Announce (02): vendor and product id at payload 8 and 10. Status (03): one byte, which the xone Linux
// driver names: bit 7 connected, bits 2-3 battery type (0 = none), bits 0-1 low / normal / high / full.
inline GipMessage ParseGip(const uint8_t* m, size_t n) {
    GipMessage g;
    if (n < kGipHeader) return g;
    std::memcpy(&g.id, m, 8);
    const uint8_t* payload = m + kGipHeader;
    const size_t len = n - kGipHeader;
    if (m[8] == 0x02 && len >= 12) {
        g.kind = GipMessage::Announce;
        g.vid = (uint16_t)(payload[8] | payload[9] << 8);
        g.pid = (uint16_t)(payload[10] | payload[11] << 8);
    } else if (m[8] == 0x03 && len >= 1) {
        g.kind = GipMessage::Status;
        const uint8_t s = payload[0];
        g.known = (s & 0x80) && (s & 0x0C);
        if (g.known) {
            static const int pct[] = { 25, 50, 75, 100 };
            static const wchar_t* text[] = { L"Low", L"Medium", L"Medium", L"Full" };
            g.percent = pct[s & 3];
            g.levelText = text[s & 3];
        }
    }
    return g;
}

}  // namespace xbox_headset
