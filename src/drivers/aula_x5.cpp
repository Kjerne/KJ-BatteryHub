// AULA Kunlun X5 mouse on its 2.4 GHz receiver 38A6:28F9 (the A7Pro headset's 38A6:0001 receiver is
// aula_headset.cpp; the protocols differ). Vendor collection FFA8:0002, 64-byte reports; two read requests:
//   0B D0 00 ...   ->  0A D0 02 SS LK ...      link: LK = 1 when the mouse is linked to the receiver
//   0B 81 00 ...   ->  0A 81 .. SS ...         battery: byte 17 = charging, 18 = level %, 19 = full
// SS (byte 3) is the reply status, 0 = ok. Nothing else is sent.
// Protocol recovered from AULA Web Hub and checked on a reporter's mouse (issue #194 there), ported from
// ferloom/Wireless-Device-Battery-Monitor (src/drivers/aula_x5.rs); not tried on hardware here.
#include "drivers.h"

namespace {

constexpr USHORT kVid = 0x38A6, kPid = 0x28F9;
constexpr int kTimeoutMs = 500;

bool IsControlCollection(const HidColl& c) {
    return c.page() == 0xFFA8 && c.usage() == 0x0002 && c.outLen() >= 64 && c.inLen() >= 64;
}

bool IsReply(const std::vector<BYTE>& r, BYTE command) {
    return r.size() > 4 && r[0] == 0x0A && r[1] == command && r[3] == 0;
}

// Sends 0B <command> and waits for its successful reply.
bool Ask(HidDev& d, BYTE command, std::vector<BYTE>& r) {
    d.Flush();
    if (!d.Write({ 0x0B, command })) return false;
    const ULONGLONG deadline = GetTickCount64() + kTimeoutMs;
    for (ULONGLONG now = GetTickCount64(); now < deadline; now = GetTickCount64()) {
        if (d.Read(r, (int)(deadline - now)) < 0) return false;
        if (IsReply(r, command)) return true;
    }
    return false;
}

// Link reply: 1 = linked, 0 = not linked, -1 = not a link reply.
int ParseLink(const std::vector<BYTE>& r) {
    if (!IsReply(r, 0xD0) || r[4] > 1) return -1;
    return r[4];
}

bool ParseBattery(const std::vector<BYTE>& r, int& percent, bool& charging, bool& full) {
    if (!IsReply(r, 0x81) || r.size() < 20 || r[18] < 1 || r[18] > 100) return false;
    percent = r[18];
    charging = r[17] == 1;
    full = r[19] == 1;
    return true;
}

}  // namespace

void PollAulaX5(PollContext& ctx) {
    // The receiver has given a level: only then is it shown asleep while the mouse is away.
    static bool answered = false;
    if (ctx.IsClaimed(kVid, kPid)) return;
    auto colls = ctx.Find(kVid, kPid, IsControlCollection);
    if (colls.empty()) return;
    HidDev d;
    if (!d.Open(*colls.front())) return;
    std::vector<BYTE> r;
    if (!Ask(d, 0xD0, r)) return;
    int link = ParseLink(r);
    if (link < 0) return;
    int percent = -1;
    bool charging = false, full = false, read = link == 1 && Ask(d, 0x81, r) && ParseBattery(r, percent, charging, full);
    if (!read && !answered) return;

    DeviceStatus s;
    s.key = L"aula:x5";
    s.name = L"AULA Kunlun X5";
    s.kind = DeviceKind::Mouse;
    s.via = L"2.4 GHz receiver";
    s.graceSec = 1800;
    if (read) {
        answered = true;
        s.percent = percent;
        s.charging = charging || full;
        s.full = full;
    } else {
        s.asleep = true;
    }
    ctx.Add(s, kVid, kPid);
}
