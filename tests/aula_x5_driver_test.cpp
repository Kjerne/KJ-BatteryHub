// AULA Kunlun X5 (38A6:28F9) with a simulated receiver: only the two read requests are sent.
// g++ -std=c++17 tests/aula_x5_driver_test.cpp src/drivers/aula_x5.cpp -o build/aula_x5_driver_test.exe
#include "../src/drivers/drivers.h"

#include <cassert>
#include <cstdio>
#include <deque>

void PollAulaX5(PollContext& ctx);

namespace {

int opens = 0, writes = 0;
bool linked = true, batteryAnswers = true;
std::vector<BYTE> battery;
std::deque<std::vector<BYTE>> pending;

HidColl Collection(USHORT pid = 0x28F9, USHORT page = 0xFFA8) {
    HidColl c;
    c.vid = 0x38A6;
    c.pid = pid;
    c.path = L"x5";
    c.caps.UsagePage = page;
    c.caps.Usage = 0x0002;
    c.caps.InputReportByteLength = c.caps.OutputReportByteLength = 64;
    return c;
}

// Issue #194 capture: linked, 71%, on battery.
std::vector<BYTE> Battery(BYTE charging, BYTE level, BYTE full, BYTE status = 0) {
    std::vector<BYTE> r = { 0x0A, 0x81, 0x2F, status, 0x05, 0xFD, 0x91, 0xA2, 0xAD, 0xF8, 0x50, 0x43, 0x01, 0x00, 0x02, 0x00, 0x00,
                            charging, level, full, 0x01 };
    r.resize(64);
    return r;
}

PollContext Poll(std::vector<HidColl> colls = { Collection() }) {
    opens = writes = 0;
    pending.clear();
    PollContext ctx;
    ctx.colls = colls;
    PollAulaX5(ctx);
    return ctx;
}

}  // namespace

bool HidDev::Open(const HidColl& c) {
    c_ = c;
    ++opens;
    return true;
}
void HidDev::Close() {}
void HidDev::Flush() {}
bool HidDev::Write(const std::vector<BYTE>& d, int) {
    assert(d.size() == 2 && d[0] == 0x0B && (d[1] == 0xD0 || d[1] == 0x81));
    ++writes;
    pending.push_back({ 0x0B, d[1], 0, 0, 0 });  // our request read back first
    if (d[1] == 0xD0) {
        std::vector<BYTE> r = { 0x0A, 0xD0, 0x02, 0x00, BYTE(linked ? 1 : 0), 0x00 };
        r.resize(64);
        pending.push_back(r);
    } else if (batteryAnswers) {
        pending.push_back(battery);
    }
    return true;
}
int HidDev::Read(std::vector<BYTE>& r, int timeoutMs) {
    assert(timeoutMs > 0 && timeoutMs <= 500);
    if (pending.empty()) return -1;
    r = pending.front();
    pending.pop_front();
    return (int)r.size();
}

int main() {
    // Other receivers and collections are not opened; nothing is listed before a first level.
    linked = true;
    battery = Battery(0, 71, 0);
    auto ctx = Poll({ Collection(0x0001), Collection(0x28F9, 0xFF90) });
    assert(ctx.out.empty() && opens == 0);
    linked = false;
    ctx = Poll();
    assert(ctx.out.empty() && writes == 1 && !ctx.IsClaimed(0x38A6, 0x28F9));
    linked = true;
    battery = Battery(0, 71, 0, 1);  // error status
    ctx = Poll();
    assert(ctx.out.empty() && writes == 2);

    // Linked, on battery.
    battery = Battery(0, 71, 0);
    ctx = Poll();
    assert(ctx.out.size() == 1 && ctx.IsClaimed(0x38A6, 0x28F9) && writes == 2);
    const DeviceStatus& s = ctx.out[0];
    assert(s.key == L"aula:x5" && s.name == L"AULA Kunlun X5" && s.kind == DeviceKind::Mouse);
    assert(s.percent == 71 && !s.charging && !s.full && !s.asleep && s.via == L"2.4 GHz receiver" && s.vid == 0x38A6);

    // Charging, then full.
    battery = Battery(1, 71, 0);
    ctx = Poll();
    assert(ctx.out.size() == 1 && ctx.out[0].charging && !ctx.out[0].full);
    battery = Battery(0, 100, 1);
    ctx = Poll();
    assert(ctx.out.size() == 1 && ctx.out[0].charging && ctx.out[0].full && ctx.out[0].percent == 100);

    // After a first level: the mouse away is shown asleep, no level.
    linked = false;
    ctx = Poll();
    assert(ctx.out.size() == 1 && ctx.out[0].asleep && ctx.out[0].percent == -1 && writes == 1);
    linked = true;
    battery = Battery(0, 0, 0);  // no level
    ctx = Poll();
    assert(ctx.out.size() == 1 && ctx.out[0].asleep);
    batteryAnswers = false;
    ctx = Poll();
    assert(ctx.out.size() == 1 && ctx.out[0].asleep);

    std::puts("AULA Kunlun X5 driver tests passed");
}
