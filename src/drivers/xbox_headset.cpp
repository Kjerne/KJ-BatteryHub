// Xbox Wireless Headset (045E:0B17) on the Xbox Wireless Adapter (045E:02E6 / 02FE) or its own USB link.
// It speaks GIP, which only Windows' own driver sees, so no HID collection carries its battery:
//  1. Windows' GameInput (the first API, v0, the only one with IGameInputDevice::GetBatteryState; Windows'
//     own GameInput.dll provides it). Interfaces and layouts are those of GameInput.h v0 in Microsoft's
//     Microsoft.GameInput package.
//  2. When GameInput gives no level: Windows' interface to the GIP driver, \\.\XboxGIP, is listened to (the
//     way Xbox LED and power-off tools open it). After its re-enumerate request each device announces itself
//     and its status messages can be read (layout in xbox_headset_protocol.h).
// Nothing is sent to a device, and GameInput is loaded only while an adapter or the headset is plugged in.
// Ported from ferloom/Wireless-Device-Battery-Monitor (GPL-3.0), issue #721 there. Not tried on hardware here.
#include "drivers.h"
#include "xbox_headset_protocol.h"

#include <cfgmgr32.h>

#include <atomic>
#include <cwctype>
#include <mutex>

using namespace xbox_headset;

namespace {

// ---- presence -------------------------------------------------------------------------------------------

std::wstring PresentUsbIds() {
    const ULONG flags = CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT;
    ULONG len = 0;
    if (CM_Get_Device_ID_List_SizeW(&len, L"USB", flags) != CR_SUCCESS || !len) return {};
    std::wstring ids(len, L'\0');
    if (CM_Get_Device_ID_ListW(L"USB", ids.data(), len, flags) != CR_SUCCESS) return {};
    for (auto& c : ids) c = (wchar_t)towupper(c);
    return ids;
}

bool HeadsetNodePresent(const std::wstring& ids) { return ids.find(L"VID_045E&PID_0B17") != std::wstring::npos; }

// An Xbox Wireless Adapter or the headset itself.
bool Plugged(const std::wstring& ids) {
    return ids.find(L"VID_045E&PID_02E6") != std::wstring::npos || ids.find(L"VID_045E&PID_02FE") != std::wstring::npos ||
           HeadsetNodePresent(ids);
}

// ---- GameInput v0 ---------------------------------------------------------------------------------------

const GUID kIidGameInputV0 = { 0x11BE2A7E, 0x4254, 0x445A, { 0x9C, 0x09, 0xFF, 0xC4, 0x0F, 0x00, 0x69, 0x18 } };
constexpr uint32_t kAnyKind = 0x010F113F;  // every GameInputKind: a headset has no controls to filter on
constexpr uint32_t kStatusConnected = 0x1;
constexpr uint32_t kBlockingEnumeration = 2;
constexpr uint32_t kCapabilityAudio = 0x1;
// Vtable slots, in the order GameInput.h declares them (IUnknown's three first).
constexpr size_t kQueryInterface = 0, kRelease = 2;
constexpr size_t kRegisterDeviceCallback = 9, kUnregisterCallback = 13;  // IGameInput
constexpr size_t kGetDeviceInfo = 3, kGetBatteryState = 5;               // IGameInputDevice

// The beginning of GameInputDeviceInfo, up to the capabilities.
struct InfoHead {
    uint32_t infoSize;
    uint16_t vendorId, productId, revision;
    uint8_t interfaceNumber, collectionNumber;
    uint16_t usage[2];
    uint16_t hardwareVersion[4], firmwareVersion[4];
    uint8_t deviceId[32], rootId[32];
    int32_t family;
    uint32_t capabilities;
};
static_assert(offsetof(InfoHead, vendorId) == 4 && offsetof(InfoHead, deviceId) == 32 && offsetof(InfoHead, capabilities) == 100,
              "GameInputDeviceInfo layout");

void* Slot(void* object, size_t slot) { return (*(void***)object)[slot]; }

struct Seen {
    uint16_t vid, pid;
    uint32_t capabilities;
    Battery battery;
};

// Filled by the callback during one enumeration; a static, so a late callback never writes through a
// dangling pointer.
std::mutex g_seenMutex;
std::vector<Seen> g_seen;

void CALLBACK OnDevice(uint64_t, void*, void* device, uint64_t, uint32_t, uint32_t) {
    if (!device) return;
    auto getInfo = (const InfoHead*(STDMETHODCALLTYPE*)(void*))Slot(device, kGetDeviceInfo);
    const InfoHead* info = getInfo(device);
    if (!info) return;
    auto getBattery = (void(STDMETHODCALLTYPE*)(void*, Battery*))Slot(device, kGetBatteryState);
    Battery b;
    getBattery(device, &b);
    std::lock_guard<std::mutex> lock(g_seenMutex);
    g_seen.push_back({ info->vendorId, info->productId, info->capabilities, b });
}

// The v0 IGameInput object, made once (null when Windows has no GameInput).
void* GameInput() {
    static void* object = [] () -> void* {
        HMODULE lib = LoadLibraryExW(L"GameInput.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!lib) return nullptr;
        auto create = (HRESULT(WINAPI*)(void**))(void*)GetProcAddress(lib, "GameInputCreate");
        void* any = nullptr;
        if (!create || FAILED(create(&any)) || !any) return nullptr;
        // Ask for v0 by its id, so that a newer library cannot hand over another layout.
        auto query = (HRESULT(STDMETHODCALLTYPE*)(void*, const GUID*, void**))Slot(any, kQueryInterface);
        void* v0 = nullptr;
        HRESULT hr = query(any, &kIidGameInputV0, &v0);
        auto release = (ULONG(STDMETHODCALLTYPE*)(void*))Slot(any, kRelease);
        release(any);
        return SUCCEEDED(hr) ? v0 : nullptr;
    }();
    return object;
}

std::vector<Seen> Enumerate() {
    static std::mutex oneAtATime;
    std::lock_guard<std::mutex> guard(oneAtATime);
    void* input = GameInput();
    if (!input) return {};
    { std::lock_guard<std::mutex> lock(g_seenMutex); g_seen.clear(); }
    using Callback = void(CALLBACK*)(uint64_t, void*, void*, uint64_t, uint32_t, uint32_t);
    auto reg = (HRESULT(STDMETHODCALLTYPE*)(void*, void*, uint32_t, uint32_t, uint32_t, void*, Callback, uint64_t*))
        Slot(input, kRegisterDeviceCallback);
    uint64_t token = 0;
    if (FAILED(reg(input, nullptr, kAnyKind, kStatusConnected, kBlockingEnumeration, nullptr, OnDevice, &token))) return {};
    auto unreg = (bool(STDMETHODCALLTYPE*)(void*, uint64_t, uint64_t))Slot(input, kUnregisterCallback);
    unreg(input, token, 2000000);
    std::lock_guard<std::mutex> lock(g_seenMutex);
    return std::move(g_seen);
}

// ---- \\.\XboxGIP listener -------------------------------------------------------------------------------

constexpr DWORD kGipReenumerate = 0x40001CD0;

struct Heard {
    bool valid = false;
    int percent = -1;
    const wchar_t* text = L"";
};
std::mutex g_heardMutex;
Heard g_heard;
std::atomic<bool> g_listening{ false };

// The headset sends its status when it likes, so a thread listens. It ends when the adapter and the
// headset are unplugged.
DWORD WINAPI ListenThread(LPVOID) {
    HANDLE h = CreateFileW(L"\\\\.\\XboxGIP", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        OVERLAPPED ov = {};
        ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        DWORD got = 0;
        bool reenumerated = false;
        if (ov.hEvent) {
            BOOL ok = DeviceIoControl(h, kGipReenumerate, nullptr, 0, nullptr, 0, &got, &ov);
            if (!ok && GetLastError() == ERROR_IO_PENDING) ok = GetOverlappedResult(h, &ov, &got, TRUE);
            reenumerated = ok != FALSE;
        }
        uint64_t headset = 0;
        bool haveHeadset = false;
        ULONGLONG checked = GetTickCount64();
        std::vector<uint8_t> buf(4096);
        while (reenumerated) {
            const ULONGLONG began = GetTickCount64();
            ResetEvent(ov.hEvent);
            DWORD n = 0;
            BOOL ok = ReadFile(h, buf.data(), (DWORD)buf.size(), &n, &ov);
            if (!ok && GetLastError() == ERROR_IO_PENDING) {
                if (WaitForSingleObject(ov.hEvent, 5000) == WAIT_OBJECT_0) {
                    ok = GetOverlappedResult(h, &ov, &n, FALSE);
                } else {
                    CancelIo(h);
                    GetOverlappedResult(h, &ov, &n, TRUE);
                    ok = FALSE;
                    n = 0;
                }
            }
            if (ok && n) {
                GipMessage m = ParseGip(buf.data(), n);
                if (m.kind == GipMessage::Announce && m.vid == kVid && m.pid == kHeadset) {
                    headset = m.id;
                    haveHeadset = true;
                } else if (m.kind == GipMessage::Status && haveHeadset && m.id == headset) {
                    std::lock_guard<std::mutex> lock(g_heardMutex);
                    g_heard = m.known ? Heard{ true, m.percent, m.levelText } : Heard{};
                }
            } else if (GetTickCount64() - began < 100) {
                Sleep(1000);  // a read that fails at once must not spin
            }
            if (GetTickCount64() - checked > 30000) {
                checked = GetTickCount64();
                if (!Plugged(PresentUsbIds())) break;
            }
        }
        if (ov.hEvent) CloseHandle(ov.hEvent);
        CloseHandle(h);
    }
    { std::lock_guard<std::mutex> lock(g_heardMutex); g_heard = {}; }
    g_listening = false;
    return 0;
}

void Listen() {
    if (g_listening.exchange(true)) return;
    HANDLE t = CreateThread(nullptr, 0, ListenThread, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
    else g_listening = false;
}

DeviceStatus Status(uint16_t pid, int percent, bool charging, const wchar_t* levelText) {
    DeviceStatus s;
    s.key = L"xbox-headset:" + Hex4(pid);
    s.name = L"Xbox Wireless Headset";
    s.kind = DeviceKind::Headset;
    s.via = L"Wireless adapter";
    s.vid = kVid;
    s.percent = percent;
    s.charging = charging;
    s.levelText = levelText;
    s.graceSec = 60;
    return s;
}

}  // namespace

void PollXboxHeadset(PollContext& ctx) {
    const std::wstring ids = PresentUsbIds();
    if (!Plugged(ids)) return;
    bool any = false;
    for (const Seen& d : Enumerate()) {
        // Controllers are read by the XInput / Windows.Gaming.Input drivers; a headset is the Microsoft
        // device with audio, or the id the headset reports, which may come without that capability.
        if (d.vid != kVid || (!(d.capabilities & kCapabilityAudio) && d.pid != kHeadset)) continue;
        int percent = -1;
        bool charging = false;
        if (!Level(d.battery, percent, charging)) continue;
        DeviceStatus s = Status(d.pid, percent, charging, L"");
        bool dup = false;
        for (const auto& o : ctx.out) dup = dup || o.key == s.key;
        if (!dup) { ctx.out.push_back(s); any = true; }
    }
    if (any) return;
    Listen();
    Heard heard;
    { std::lock_guard<std::mutex> lock(g_heardMutex); heard = g_heard; }
    // Only while the headset's own node is there: switched off, it must not keep its last level.
    if (heard.valid && HeadsetNodePresent(ids)) ctx.out.push_back(Status(kHeadset, heard.percent, false, heard.text));
}
