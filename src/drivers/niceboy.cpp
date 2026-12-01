// Niceboy MW400 wireless mouse on its 2.4 GHz "Wireless Receiver" (248A:FA02), and Genesis Zircon mice (below).
// Protocol from the Niceboy MW400 configuration app (Niceboy MW400.exe, WillGetBatteryThread and the
// RefreshBatteryStatus slot), its "Threadread bat" debug output, and replies read from an MW400:
//  * Collection: interface 0, the vendor collection with report 05 (usage 0001:0000, 33 bytes in and out).
//  * Request (interrupt OUT): [05][24][FA][48][00 ...]. The app sends it about every 27 s.
//  * Reply (input report 05): [05][xx][FA][48][lo][hi][charging][...]; the app only accepts [3] = 48.
//    raw = lo | hi << 8, millivolts = raw * 990 / 240. lo, hi and charging all 0: mouse not linked.
//  * Percent: the app's own table in 10% steps (>= 4200 mV 100%, 4100 90%, 4000 80%, 3900 70%,
//    3800 60%, 3700 50%, 3500 40%, 3400 30%, 3200 20%, else 10%).
//    Example: 05 49 FA 48 EA 03 00 = raw 1002 = 4133 mV = 90%, not charging.
// The 248A vendor id is shared by other Telink receivers (Machenike, Delux, Darmoshark, Ajazz), so only
// this exact product id is matched.
// Genesis Zircon mice (331A) take the same request on the same kind of collection: a USBPcap capture of a
// Zircon 660 (502D) answered 05 28 FA 48 08 04 00 = 4257 mV, 100%, as Genesis' app showed. 502E (660 Pro)
// and 503C (500 G2, on another interface) report the same collection but are unconfirmed; a receiver that
// does not answer is not listed. From ferloom/Wireless-Device-Battery-Monitor (src/drivers/niceboy.rs).
#include "drivers.h"

namespace {
constexpr BYTE kReport = 0x05;
constexpr int kReplyTimeoutMs = 500;

struct Model {
    USHORT vid, pid;
    int iface;  // interface of the vendor collection, -1 for any
    const wchar_t* key;
    const wchar_t* name;
};
constexpr Model kModels[] = {
    { 0x248A, 0xFA02, 0, L"niceboy:FA02", L"Niceboy MW400" },
    { 0x331A, 0x502D, -1, L"zircon:502D", L"Genesis Zircon 660" },
    { 0x331A, 0x502E, -1, L"zircon:502E", L"Genesis Zircon 660 Pro" },
    { 0x331A, 0x503C, -1, L"zircon:503C", L"Genesis Zircon 500 G2" },
};

bool IsVendorCollection(const HidColl& c) {
    return c.page() == 0x0001 && c.usage() == 0x0000 && c.inLen() == 33 && c.outLen() == 33;
}

int PercentFromMillivolts(int mv) {
    static const int kMv[] = { 4200, 4100, 4000, 3900, 3800, 3700, 3500, 3400, 3200 };
    static const int kPct[] = { 100, 90, 80, 70, 60, 50, 40, 30, 20 };
    for (size_t i = 0; i < sizeof(kMv) / sizeof(kMv[0]); i++)
        if (mv >= kMv[i]) return kPct[i];
    return 10;
}

bool IsBatteryReply(const std::vector<BYTE>& r) {
    return r.size() >= 7 && r[0] == kReport && r[2] == 0xFA && r[3] == 0x48;
}

// Waits for the battery reply, skipping any other report 05 traffic, until one absolute deadline.
bool ReadBatteryReply(HidDev& d, std::vector<BYTE>& r) {
    ULONGLONG end = GetTickCount64() + kReplyTimeoutMs;
    for (;;) {
        LONGLONG left = (LONGLONG)end - (LONGLONG)GetTickCount64();
        if (left <= 0 || d.Read(r, (int)left) < 0) return false;
        if (IsBatteryReply(r)) return true;
    }
}

void PollModel(PollContext& ctx, const Model& m) {
    for (const HidColl* c : ctx.Find(m.vid, m.pid, [&m](const HidColl& c) {
             return (m.iface < 0 || c.iface == m.iface) && IsVendorCollection(c);
         })) {
        HidDev d;
        if (!d.Open(*c)) continue;
        d.Flush();
        std::vector<BYTE> r;
        if (!d.Write({ kReport, 0x24, 0xFA, 0x48 }) || !ReadBatteryReply(d, r)) continue;
        DeviceStatus s;
        s.key = m.key;
        s.name = m.name;
        s.kind = DeviceKind::Mouse;
        s.via = L"2.4 GHz receiver";
        s.graceSec = 1800;
        if ((r[4] | r[5] | r[6]) == 0) {
            s.asleep = true;  // receiver answered, mouse asleep or off: keep the last level
        } else {
            s.millivolts = (r[4] | (r[5] << 8)) * 990 / 240;
            s.percent = PercentFromMillivolts(s.millivolts);
            s.charging = r[6] != 0;
        }
        ctx.Add(s, m.vid, m.pid);
        break;
    }
}
}  // namespace

void PollNiceboy(PollContext& ctx) {
    for (const Model& m : kModels)
        if (!ctx.IsClaimed(m.vid, m.pid)) PollModel(ctx, m);
}
