// BatteryHub - tray app showing the battery level of wireless mice, headsets and Bluetooth devices.
#include <windows.h>
#include "app_identity.h"
#include <shellapi.h>
#include <commdlg.h>
#include <dbt.h>
#include <initguid.h>
#include <hidclass.h>
#include <bthdef.h>
#include <bluetoothapis.h>

#include <algorithm>
#include <atomic>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <functional>
#include <memory>
#include <cwchar>
#include <cwctype>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "device_aliases.h"
#include "alert_rules.h"
#include "devices.h"
#include "battery_history.h"
#include "battery_intelligence.h"
#include "dashboard.h"
#include "coarse_level.h"
#include "charge_estimate.h"
#include "i18n.h"
#include "json_output.h"
#include "labels.h"
#include "reading_freshness.h"
#include "status_json.h"
#include "refresh_policy.h"
#include "memory_trim.h"
#include "device_prefs.h"
#include "icon_image.h"
#include "headset_settings.h"
#include "drivers/headsetcontrol.h"
#include "drivers/hidpp_events.h"
#include "hid_listener.h"
#include "controller_idle.h"
#include "controller_idle_model.h"
#include "report.h"
#include "rename_dialog.h"
#include "offset_dialog.h"
#include "widget.h"
#include "panel.h"
#include "windhawk.h"
#include "app_version.h"
#include "update_win.h"
#include "update_apply.h"
#include "ui_dialog.h"

void SetAutoDetectEnabled(bool on);  // src/drivers/autodetect.cpp

namespace {

constexpr UINT WM_TRAY = WM_APP + 1;
constexpr UINT WM_RESULTS = WM_APP + 2;
constexpr UINT WM_WIDGET_CLICK = WM_APP + 3;
constexpr UINT WM_DEVICE_EVENT = WM_APP + 4;  // lParam: ms to wait before polling (PR #535)
constexpr UINT WM_IDLE_DISCONNECTED = WM_APP + 6;  // lParam: new IdleNotice (a controller was disconnected)
constexpr UINT WM_HSC_RESULT = WM_APP + 40;   // a headset setting finished; lParam: hsc::ApplyResult* (deleted here)
constexpr UINT_PTR TIMER_DEBOUNCE = 1;
constexpr UINT_PTR TIMER_WIDGET = 2;
constexpr UINT_PTR TIMER_ALERT_ICON = 3;
constexpr UINT_PTR TIMER_RESUME = 4;
constexpr GUID kConsoleDisplayStateGuid = {
    0x6fe69556, 0x704a, 0x47a0, { 0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47 }
};
// "Check battery every" choices in seconds; 60 is the default. A poll resets an awake device's sleep timer,
// so a device only sleeps if its timer is shorter than the interval.
constexpr DWORD POLL_SECONDS[] = { 30, 60, 120, 300, 600, 900, 1800, 3600 };
constexpr int LOW_BATTERY = 15;
constexpr UINT PLACEHOLDER_ID = 1;
constexpr UINT ALERT_ICON_ID = 2;

enum MenuId : UINT {
    ID_REFRESH = 100, ID_AUTOSTART, ID_HIDE_LAST_KNOWN, ID_WIDGET_BACKGROUND, ID_EXIT, ID_MODE_WIDGET, ID_MODE_TRAY, ID_REPORT,
    ID_BRAND_COLORS, ID_STACKED, ID_SHOW_DISCONNECTED, ID_RECORD_HISTORY, ID_DIM_SLEEPING,
    ID_TRAY_WHEN_EMPTY, ID_MAKE_ROOM, ID_FAR_LEFT, ID_PERCENT_SIGN, ID_RING_STYLE, ID_BEFORE_APPS, ID_CONNECTION_ICONS, ID_KEEP_MOUSE_LAST_KNOWN, ID_SHORT_RUNTIME_ALERT, ID_HOVER_CARD, ID_HOVER_CHART, ID_TRAY_DEVICE_ICONS, ID_ANIMATE_CHARGING, ID_TRACK_SINCE, ID_TRACK_AWAKE, ID_TRACK_EMPTY, ID_RUNTIME_WIDGET, ID_MODE_MYFINDER,
    ID_OPEN_HISTORY, ID_CLICK_HISTORY, ID_FORK_PAGE, ID_FOLLOW_WINDHAWK,
    ID_CHARGED_ALERT, ID_TIERED_ALERTS, ID_DASHBOARD, ID_REPORT_BUG, ID_AUTO_DETECT,
    ID_PLACE_AUTO, ID_PLACE_TOP, ID_PLACE_TRAY, ID_PLACE_BOTTOM,  // "Position on a vertical taskbar"
    ID_CHART_DAYS_FIRST = 800,  // "Card chart period": ID_CHART_DAYS_FIRST + index in kChartDays
    ID_KEEP_DAYS_FIRST = 820,   // "Keep battery history": ID_KEEP_DAYS_FIRST + index in kKeepDays
    ID_GLOW_FIRST = 840,        // "Glow behind colored icons": ID_GLOW_FIRST + index in kGlowSteps
    ID_POSITION_FIRST = 700,  // "Position on the taskbar": ID_POSITION_FIRST + 0..5, then the custom value
    ID_POLL_FIRST = 500,  // "Check battery every": ID_POLL_FIRST + 0..7
    ID_LIMIT_OFF = 600, ID_LIMIT_FIRST,  // "Notify when charged to": off, then alerts::kChargeLimits
    ID_UPDATE = 200, ID_AUTO_UPDATE,
    ID_LANG_AUTO = 400, ID_LANG_ADD, ID_LANG_FIRST,  // "Language": ID_LANG_FIRST + 0..63
    ID_MONITOR_ALL = 300, ID_MONITOR_MAIN, ID_MONITOR_FIRST,  // "Show the widget on": ID_MONITOR_FIRST + 0..31
    ID_DEVICE_FIRST = 1000
};
enum DeviceCmd : UINT {
    DEV_TOGGLE, DEV_LEFT, DEV_RIGHT, DEV_RENAME, DEV_RESET_NAME, DEV_HISTORY,
    DEV_ALERT_FIRST = 6, DEV_ALERT_DEFAULT = DEV_ALERT_FIRST + 8, DEV_ALERT_OFF, DEV_FORGET, DEV_COLOR, DEV_COLOR_RESET,
    DEV_DASHBOARD, DEV_BATTERY_ONLY, DEV_RESET_MEASUREMENTS, DEV_ICON_FILE, DEV_ICON_BUILTIN, DEV_SEPARATE, DEV_NO_IDLE,
    DEV_WARN_FIRST = 32,  // DEV_WARN_FIRST + 0..6: kWarnLevels ("Red at or below")
    DEV_JOIN_FIRST = 64,  // DEV_JOIN_FIRST + 0..63: another device to join with
    DEV_STRIDE = 128
};
constexpr UINT ID_DISPLAYFUSION = 340;  // "Also on DisplayFusion taskbars"
constexpr UINT ID_HEADSET_CONTROLS = 900, ID_AFTER_APPS = 901, ID_RING_CROWDED = 902;
constexpr UINT ID_HEIGHT_FIRST = 910;   // "Height on the taskbar": ID_HEIGHT_FIRST + index in HEIGHT_OFFSETS
constexpr UINT ID_IDLE_OFF = 920, ID_IDLE_FIRST = 921;  // "Disconnect idle Bluetooth controllers": off, controller_idle::kIntervals
// A headset's settings: ID_HSC_FIRST + device index * kSlotCount + headset_settings slot (first 64 devices).
constexpr UINT ID_HSC_FIRST = 0xE000, HSC_MAX_DEVICES = 64;
// "Red at or below" levels; 15 is the default.
const int kWarnLevels[] = { 50, 40, 30, 20, 15, 10, 5 };

const wchar_t* kAppName = L"BatteryHub";
const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t* kRunValue = APP_RUN_VALUE;

const wchar_t* kSettingsKey = APP_KEY;

HINSTANCE g_inst;
HWND g_hwnd;
HANDLE g_refreshEvt, g_stopEvt, g_worker;
// Push-event emitters (PR #535): a Logitech mouse switched on behind a receiver that stays plugged in
// produces no Windows event, so without them it would only show up at the next poll.
std::vector<std::unique_ptr<IEventSource>> g_sources;
struct WindowRefreshSink final : IRefreshSink {
    // Called on a listener thread: hand it to the window, which debounces it like a USB change.
    void RequestRefresh(std::uint32_t delayMs) override { PostMessageW(g_hwnd, WM_DEVICE_EVENT, 0, (LPARAM)delayMs); }
} g_refreshSink;
UINT g_taskbarCreatedMsg;
bool g_lightTaskbar;
bool g_myFinder = false;  // widget mode on MyDockFinder's bar instead of the taskbar (PR #251)
bool g_wantWidget = true;      // user's choice: taskbar widget (default) or tray icons
bool g_useWidget = false;      // what is actually shown right now
bool g_hideLastKnown = false;  // hide (last known) / asleep devices from taskbar and tray
bool g_trayWhenEmpty = false;  // taskbar mode: swap the strip for the tray placeholder while no device is shown
bool g_emptyToTray = false;    // that swap is in effect right now
bool g_showDisconnectedDevices = false;  // opt-in, explicit driver-reported offline devices only
bool g_dimSleeping = true;  // dim a sleeping device's last known value (menu option, on by default)
bool g_recordHistory = true;  // save readings for "Battery history..." (menu option, on by default)
bool g_clickHistory = true;   // left-click a device (strip or tray icon) opens its history; right-click: the menu
int g_chargeLimit = 0;        // "Notify when charged to" 80/85/90%, 0 = off (the default)
bool g_shortRuntimeAlert = true;  // "charge today" notification when the time-to-empty is under 12 h (menu option)
bool g_chargedAlert = true;   // "fully charged" notification (PR #3946)
bool g_tieredAlerts = true;   // extra low-battery warnings at 10% and 5% (PR #3946)
bool g_headsetControls = false;  // "Headset controls (HeadsetControl)": per-headset settings (off by default)
bool g_autoDetect = false;  // "Try to read unknown devices": shared protocol families on unclaimed devices (off by default)
bool g_displayFusionBars = false;  // also on DisplayFusion's taskbars (off by default)
bool g_hoverCard = true;       // card when the mouse rests on a device (off: plain tooltip)
bool g_hoverChart = true;      // chart in that card
constexpr int kChartDays[] = { 1, 7, 14, 30 };
int g_cardChartDays = 30;      // how far back the card's chart reaches (and as far ahead for the forecast)
int LoadCardChartDays() {
    DWORD v = 30, sz = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, APP_KEY, L"CardChartDays", RRF_RT_REG_DWORD, nullptr, &v, &sz);
    for (int d : kChartDays) if ((int)v == d) return d;
    return 30;
}
constexpr int kKeepDays[] = { 30, 90, 365, 0 };  // "Keep battery history": 0 = all time
int g_keepDays = battery_history::kDefaultKeepDays;
// -1 when never chosen (see the start-up code: an existing longer history is then kept).
int LoadKeepDays() {
    DWORD v = 0, sz = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, APP_KEY, L"HistoryKeepDays", RRF_RT_REG_DWORD, nullptr, &v,
                     &sz) != ERROR_SUCCESS)
        return -1;
    for (int d : kKeepDays) if ((int)v == d) return d;
    return battery_history::kDefaultKeepDays;
}
void SaveKeepDays(int days) {
    DWORD v = (DWORD)days;
    RegSetKeyValueW(HKEY_CURRENT_USER, APP_KEY, L"HistoryKeepDays", REG_DWORD, &v, sizeof(v));
}
void SaveCardChartDays(int days) {
    DWORD v = (DWORD)days;
    RegSetKeyValueW(HKEY_CURRENT_USER, APP_KEY, L"CardChartDays", REG_DWORD, &v, sizeof(v));
}
bool g_animateCharging = false;  // charging icons fill in a loop on the taskbar (menu option, PR #2463)
bool g_trayDeviceIcons = false;  // tray mode: device symbol + level bar instead of the number (PR #1632)
bool g_runtimeWidget = false;  // optionally show estimated remaining hours instead of % in taskbar widget
std::wstring g_widgetMonitor = L"all";  // which taskbars show the widget: "all", "main" or one monitor id
bool g_widgetBackground = false;  // draw a plate behind the taskbar text (transparent taskbar themes)
bool g_stacked = false;      // icon above the percentage (menu option)
bool g_showPercentSign = true;  // include '%' in taskbar battery labels (menu option)
bool g_ringStyle = false;  // device icon inside a battery ring (menu option, PR #110)
bool g_connectionIcons = false;  // wireless mark for 2.4 GHz devices (menu option, PR #2277)
bool g_makeRoom = true;      // step past other apps' taskbar widgets (menu option)
// "Position on the taskbar": distance from the notification area in DPI-independent pixels. Stored as
// the TaskbarOffset value the widget has always read, so a value set by hand keeps working.
const int POSITION_OFFSETS[] = { 0, 40, 80, 120, 160, 200 };
widget::VerticalPlace g_verticalPlace = widget::VerticalPlace::Auto;  // column position on a left / right taskbar
bool g_farLeft = false;      // widget at the left end of the taskbar instead of next to the clock (menu option)
bool g_beforeApps = false;   // widget just left of the taskbar apps (menu option, PR #760)
bool g_afterApps = false;    // widget just right of the last taskbar app ("next to the icons")
bool g_ringWhenCrowded = true;  // the narrower ring style while the widget would cover task buttons
int g_heightOffset = 0;      // "Height on the taskbar": DPI-independent pixels, - up / + down
const int HEIGHT_OFFSETS[] = { -15, -10, -5, 0, 5, 10, 15 };
void RefreshSoon(UINT ms);
bool g_keepMouseLastKnown = false;  // with "Hide last known", still show mice (menu option, PR #1422)
bool g_brandColors = false;  // off by default; known brands get their color (Razer green, Logitech blue, ...)
constexpr int kGlowSteps[] = { 0, 50, 100, 160, 230 };  // "Glow behind colored icons", percent of the default
int g_glow = 100;
bool g_followWindhawk = true;  // experimental: follow a tray moved by Windhawk taskbar mods (when Windhawk is found)
bool g_windhawk = false;       // Windhawk found at startup
std::atomic<DWORD> g_pollIntervalMs{ 60 * 1000 };  // set from the menu, read by the worker thread
bool g_trackSince = false, g_trackAwake = false, g_trackEmpty = false;  // "Battery tracking" menu, off by default
bool g_demo = false;         // --demo (see DemoDevices)
std::wstring g_panelShots;   // --panel-shots <folder>
std::wstring g_stripShot;    // --strip-shot <file.bmp>
std::wstring g_updatedAt;    // "14:02", when the last poll finished (the panel's footer)
bool g_trace = false;        // --trace: one line per poll in %TEMP%\kj-batteryhub-trace.log (PR #303)
std::atomic<long> g_lastCount{ 0 };  // devices in the previous poll, to spot one that went missing

// Battery tracking: when each device was last charged and roughly how long it was awake since.
// One REG_BINARY value per device key under HKCU\Software\KJ-BatteryHub\ChargeTracker.
const wchar_t* kTrackerKey = APP_KEY L"\\ChargeTracker";
struct ChargeRecord {
    ULONGLONG since = 0;     // when the last charge ended, in seconds since 1601 (0 = not yet)
    ULONGLONG awakeSec = 0;  // seconds awake since then
    LONGLONG lastPct = -1;   // last live level (a jump up means it was charged)
};

struct TrayEntry {
    UINT uid = 0;
    DeviceStatus st;
    int lastPct = -1;        // last known percentage, kept while the device sleeps
    ULONGLONG lastSeen = 0;
    ULONGLONG lastReadingTick = 0;  // last confirmed battery sample (PR #2143), for "Last reading: 5 min ago"
    bool added = false;
    bool lowWarned = false;
    bool chargedWarned = false;  // "fully charged" already shown during this charge (PR #3946)
    int missStreak = 0;      // consecutive polls the device was missing from (PR #303)
    bool limitWarned = false;  // "unplug at 80%" already shown during this charge
    bool shortWarned = false;  // "charge today" already shown during this discharge
    charge::Tracker charge;    // readings of the current charge, for "full in ~40 min"
    std::wstring iconSig;    // what the current icon shows, to avoid needless redraws
    HICON icon = nullptr;
    ChargeRecord chargeRecord;  // battery tracking (PR #3648)
    bool chargeLoaded = false;
};
std::map<std::wstring, TrayEntry> g_entries;
std::vector<std::wstring> g_unsupported;  // seen wireless mice / keyboards without a battery driver, menu only (PR #2463)
std::map<std::wstring, alerts::LowLatch> g_alertLatches;  // survive transient removal of a device
bool g_alertIconAdded = false;  // short-lived tray icon for widget-mode notifications
bool g_placeholder = false;
HICON g_placeholderIcon = nullptr;
ULONGLONG g_lastPollTick = 0;  // when the previous poll's results arrived

ULONGLONG NowSec() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return (((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime) / 10000000;
}

// A new charge cycle starts while the device charges or is full on power, when it is first seen, or when its level
// rose by 10 points or more (no charging flag, or charged while the app was closed). Each answered poll adds up to
// one interval awake.
void TrackCharge(TrayEntry& e, const DeviceStatus& s, ULONGLONG sampleMs) {
    ChargeRecord& r = e.chargeRecord;
    if (!e.chargeLoaded) {
        DWORD sz = sizeof(r);
        LSTATUS st = RegGetValueW(HKEY_CURRENT_USER, kTrackerKey, s.key.c_str(), RRF_RT_REG_BINARY, nullptr, &r, &sz);
        if (st != ERROR_SUCCESS || sz != sizeof(r))
            r = ChargeRecord{};
        e.chargeLoaded = true;
    }
    ChargeRecord before = r;
    bool awake = s.connected && !s.asleep && s.percent >= 0;
    if (s.charging || s.full || !r.since || (awake && r.lastPct >= 0 && s.percent >= r.lastPct + 10)) {
        r.since = NowSec();
        r.awakeSec = 0;
    } else if (awake) {
        r.awakeSec += sampleMs / 1000;
    }
    if (awake) r.lastPct = s.percent;
    if (memcmp(&before, &r, sizeof(r)) != 0)
        RegSetKeyValueW(HKEY_CURRENT_USER, kTrackerKey, s.key.c_str(), REG_BINARY, &r, sizeof(r));
}

std::wstring Duration(ULONGLONG sec) {
    std::wstring d = std::to_wstring(sec / 86400), h = std::to_wstring(sec / 3600 % 24);
    std::wstring m = std::to_wstring(sec / 60 % 60);
    if (sec >= 86400) return TF(L"{days} d {hours} h", { { L"days", d }, { L"hours", h } });
    if (sec >= 3600) return TF(L"{hours} h {minutes} min", { { L"hours", h }, { L"minutes", m } });
    return TF(L"{minutes} min", { { L"minutes", m } });
}

// User-supplied names are presentation-only, keyed by stable DeviceStatus.key.
// Driver identity, HID polling, brand detection and device diagnostics are unchanged.
aliases::AliasMap g_aliases;

std::wstring DisplayName(const TrayEntry& e) {
    return aliases::DisplayName(g_aliases, e.st.key, e.st.name);
}

void LoadAliases() {
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"DeviceAliases", RRF_RT_REG_MULTI_SZ,
                     nullptr, nullptr, &size) != ERROR_SUCCESS) return;
    if (size < 2 * sizeof(wchar_t) || size > 128 * 1024 || size % sizeof(wchar_t)) return;
    std::vector<wchar_t> data(size / sizeof(wchar_t), 0);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"DeviceAliases", RRF_RT_REG_MULTI_SZ,
                     nullptr, data.data(), &size) == ERROR_SUCCESS)
        g_aliases = aliases::Decode(data.data(), size / sizeof(wchar_t));
}

void SaveAliases() {
    auto data = aliases::Encode(g_aliases);
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"DeviceAliases", REG_MULTI_SZ,
                    data.data(), (DWORD)(data.size() * sizeof(wchar_t)));
}

// A device's own colour (Choose color... in its options), over its brand colour: key -> "RRGGBB".
aliases::AliasMap g_deviceColors;

void LoadDeviceColors() {
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"DeviceColors", RRF_RT_REG_MULTI_SZ,
                     nullptr, nullptr, &size) != ERROR_SUCCESS) return;
    if (size < 2 * sizeof(wchar_t) || size > 128 * 1024 || size % sizeof(wchar_t)) return;
    std::vector<wchar_t> data(size / sizeof(wchar_t), 0);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"DeviceColors", RRF_RT_REG_MULTI_SZ,
                     nullptr, data.data(), &size) == ERROR_SUCCESS)
        g_deviceColors = aliases::Decode(data.data(), size / sizeof(wchar_t));
}

void SaveDeviceColors() {
    if (g_deviceColors.empty()) {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"DeviceColors");
        return;
    }
    auto data = aliases::Encode(g_deviceColors);
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"DeviceColors", REG_MULTI_SZ,
                    data.data(), (DWORD)(data.size() * sizeof(wchar_t)));
}

bool OwnColor(const std::wstring& key, COLORREF& out) {
    auto it = g_deviceColors.find(key);
    if (it == g_deviceColors.end() || it->second.size() != 6) return false;
    wchar_t* end = nullptr;
    unsigned long v = wcstoul(it->second.c_str(), &end, 16);
    if (!end || *end) return false;
    out = RGB((v >> 16) & 255, (v >> 8) & 255, v & 255);
    return true;
}

// ---- helpers ----------------------------------------------------------------------------------

UINT StableId(const std::wstring& key) {
    UINT h = 2166136261u;
    for (wchar_t c : key) { h ^= c; h *= 16777619u; }
    return (h & 0x7FFFFFFF) | 0x100;
}

bool ReadLightTaskbar() {
    DWORD v = 0, sz = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &sz) == ERROR_SUCCESS)
        return v != 0;
    return false;
}

void ApplyMenuTheme(bool light) {
    using SetPreferredAppModeFn = int(WINAPI*)(int);
    using FlushMenuThemesFn = void(WINAPI*)();
    static HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    static auto setMode = ux ? (SetPreferredAppModeFn)GetProcAddress(ux, MAKEINTRESOURCEA(135)) : nullptr;
    static auto flush = ux ? (FlushMenuThemesFn)GetProcAddress(ux, MAKEINTRESOURCEA(136)) : nullptr;
    if (setMode) setMode(light ? 3 : 2);
    if (flush) flush();
}

std::wstring ExePath() {
    wchar_t p[MAX_PATH];
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    return p;
}

// Devices the user chose to hide (by key), stored as a REG_MULTI_SZ.
std::set<std::wstring> g_hidden;

void LoadHidden() {
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"HiddenDevices", RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS || !size)
        return;
    std::vector<wchar_t> buf(size / sizeof(wchar_t) + 1, 0);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"HiddenDevices", RRF_RT_REG_MULTI_SZ, nullptr, buf.data(), &size) != ERROR_SUCCESS)
        return;
    for (const wchar_t* p = buf.data(); *p; p += wcslen(p) + 1) g_hidden.insert(p);
}

void SaveHidden() {
    std::wstring multi;
    for (const auto& k : g_hidden) { multi += k; multi.push_back(L'\0'); }
    multi.push_back(L'\0');
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"HiddenDevices", REG_MULTI_SZ, multi.data(), (DWORD)(multi.size() * sizeof(wchar_t)));
}

bool IsHidden(const std::wstring& key) { return g_hidden.count(key) != 0; }

// The user's left-to-right order (device keys), stored as a REG_MULTI_SZ. Devices not in it follow
// in the default order (by type, then name).
std::vector<std::wstring> g_order;

void LoadOrder() {
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"DeviceOrder", RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS || !size)
        return;
    std::vector<wchar_t> buf(size / sizeof(wchar_t) + 1, 0);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"DeviceOrder", RRF_RT_REG_MULTI_SZ, nullptr, buf.data(), &size) != ERROR_SUCCESS)
        return;
    for (const wchar_t* p = buf.data(); *p; p += wcslen(p) + 1) g_order.push_back(p);
}

void SaveOrder() {
    if (g_order.size() > 64) g_order.resize(64);  // forget long-gone devices
    std::wstring multi;
    for (const auto& k : g_order) { multi += k; multi.push_back(L'\0'); }
    multi.push_back(L'\0');
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"DeviceOrder", REG_MULTI_SZ, multi.data(), (DWORD)(multi.size() * sizeof(wchar_t)));
}

bool IsEntryHidden(const TrayEntry& e) {
    if (IsHidden(e.st.key)) return true;
    // An explicitly offline device is not just a stale battery reading.
    if (g_showDisconnectedDevices && !e.st.connected) return false;
    // A mouse sleeps between uses; its last level stays useful (PR #1422, opt-in).
    if (g_hideLastKnown && g_keepMouseLastKnown && e.st.kind == DeviceKind::Mouse && e.lastPct >= 0) return false;
    return g_hideLastKnown && (e.st.asleep || (e.st.percent < 0 && e.lastPct >= 0));
}

bool ShouldDim(const DeviceStatus& s) {
    // An explicitly offline device keeps its dimmed "x", whatever the sleeping-device choice is.
    if (!s.connected) return true;
    // A sleeping device has no fresh reading: keep the last one, optionally at full brightness.
    if (s.asleep && !g_dimSleeping) return false;
    return s.percent < 0;
}

bool LoadBoolSetting(const wchar_t* name, bool defaultVal) {
    DWORD v = defaultVal ? 1 : 0, sz = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, name, RRF_RT_REG_DWORD, nullptr, &v, &sz);
    return v != 0;
}

void SaveBoolSetting(const wchar_t* name, bool on) {
    DWORD v = on ? 1 : 0;
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, name, REG_DWORD, &v, sizeof(v));
}

// A REG_MULTI_SZ with one "device-key<TAB>threshold" entry per override.
// Threshold -1 disables alerts; a missing key uses the default 15%.
std::map<std::wstring, int> g_alertOverrides;

void LoadAlertThresholds() {
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"AlertThresholds", RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS ||
        size < 2 * sizeof(wchar_t) || size > 128 * 1024) return;
    std::vector<wchar_t> buf(size / sizeof(wchar_t) + 2, 0);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"AlertThresholds", RRF_RT_REG_MULTI_SZ, nullptr, buf.data(), &size) != ERROR_SUCCESS)
        return;
    size_t limit = size / sizeof(wchar_t);
    for (size_t i = 0; i < limit && buf[i];) {
        size_t end = i;
        while (end < limit && buf[end]) ++end;
        if (end == limit) break;
        std::wstring item(buf.data() + i, end - i);
        size_t sep = item.rfind(L'\t');
        if (sep != std::wstring::npos && sep != 0) {
            std::wstring value = item.substr(sep + 1);
            wchar_t* tail = nullptr;
            long n = std::wcstol(value.c_str(), &tail, 10);
            if (tail != value.c_str() && *tail == 0 && n >= -1 && n <= 40 && alerts::ValidOverride((int)n))
                g_alertOverrides[item.substr(0, sep)] = (int)n;
        }
        i = end + 1;
    }
}

void SaveAlertThresholds() {
    std::wstring multi;
    for (const auto& [key, threshold] : g_alertOverrides) {
        multi += key + L"\t" + std::to_wstring(threshold);
        multi.push_back(L'\0');
    }
    multi.push_back(L'\0');
    if (multi.size() == 1) multi.push_back(L'\0');
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"AlertThresholds", REG_MULTI_SZ,
                    multi.data(), (DWORD)(multi.size() * sizeof(wchar_t)));
}

bool LoadWidgetMode() { return LoadBoolSetting(L"TaskbarWidget", true); }
void SaveWidgetMode(bool on) { SaveBoolSetting(L"TaskbarWidget", on); }
bool LoadHideLastKnown() { return LoadBoolSetting(L"HideLastKnownDevices", false); }
void SaveHideLastKnown(bool on) { SaveBoolSetting(L"HideLastKnownDevices", on); }
bool LoadTrayWhenEmpty() { return LoadBoolSetting(L"MoveToTrayWhenEmpty", false); }
void SaveTrayWhenEmpty(bool on) { SaveBoolSetting(L"MoveToTrayWhenEmpty", on); }
bool LoadShowDisconnectedDevices() { return LoadBoolSetting(L"ShowDisconnectedDevices", false); }
void SaveShowDisconnectedDevices(bool on) { SaveBoolSetting(L"ShowDisconnectedDevices", on); }
bool LoadDimSleeping() { return LoadBoolSetting(L"DimSleepingDevices", true); }
void SaveDimSleeping(bool on) { SaveBoolSetting(L"DimSleepingDevices", on); }
bool LoadRecordHistory() { return LoadBoolSetting(L"RecordBatteryHistory", true); }
bool LoadMakeRoom() { return LoadBoolSetting(L"MakeRoomForOtherWidgets", true); }
void SaveMakeRoom(bool on) { SaveBoolSetting(L"MakeRoomForOtherWidgets", on); }
// Signed: stored as a DWORD, read back as int, so negative values move the widget towards the tray.
int LoadTaskbarOffset() {
    DWORD v = 0, sz = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"TaskbarOffset", RRF_RT_REG_DWORD, nullptr, &v, &sz);
    return (int)v;
}
void SaveTaskbarOffset(int px) {
    DWORD v = (DWORD)px;
    if (px) RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"TaskbarOffset", REG_DWORD, &v, sizeof(v));
    else RegDeleteKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"TaskbarOffset");
}
void SaveRecordHistory(bool on) { SaveBoolSetting(L"RecordBatteryHistory", on); }
bool LoadRuntimeWidget() { return LoadBoolSetting(L"EstimatedRuntimeInWidget", false); }
void SaveRuntimeWidget(bool on) { SaveBoolSetting(L"EstimatedRuntimeInWidget", on); }
bool LoadWidgetBackground() { return LoadBoolSetting(L"WidgetBackground", false); }
void SaveWidgetBackground(bool on) { SaveBoolSetting(L"WidgetBackground", on); }
std::wstring LoadWidgetMonitor() {
    wchar_t buf[512] = {};
    DWORD size = sizeof(buf) - sizeof(wchar_t);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"WidgetMonitor", RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS && buf[0])
        return buf;
    return LoadBoolSetting(L"OtherTaskbars", true) ? L"all" : L"main";  // the earlier on/off toggle
}
void SaveWidgetMonitor(const std::wstring& v) {
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"WidgetMonitor", REG_SZ, v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
}
void SetWidgetMonitor(const std::wstring& v) {
    g_widgetMonitor = v;
    SaveWidgetMonitor(v);
    widget::SetMonitorChoice(v);
}
bool LoadStacked() { return LoadBoolSetting(L"StackedLayout", false); }
void SaveStacked(bool on) { SaveBoolSetting(L"StackedLayout", on); }
bool LoadShowPercentSign() { return LoadBoolSetting(L"ShowPercentSign", true); }
void SaveShowPercentSign(bool on) { SaveBoolSetting(L"ShowPercentSign", on); }
bool LoadRingStyle() { return LoadBoolSetting(L"RingStyle", false); }
void SaveRingStyle(bool on) { SaveBoolSetting(L"RingStyle", on); }
bool LoadConnectionIcons() { return LoadBoolSetting(L"ConnectionIcons", false); }
void SaveConnectionIcons(bool on) { SaveBoolSetting(L"ConnectionIcons", on); }
widget::VerticalPlace LoadVerticalPlace() {
    DWORD v = 0, sz = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"VerticalPlace", RRF_RT_REG_DWORD, nullptr, &v, &sz);
    return v == 1 ? widget::VerticalPlace::Top : v == 2 ? widget::VerticalPlace::AboveTray
         : v == 3 ? widget::VerticalPlace::Bottom : widget::VerticalPlace::Auto;
}
void SaveVerticalPlace(widget::VerticalPlace p) {
    DWORD v = p == widget::VerticalPlace::Top ? 1 : p == widget::VerticalPlace::AboveTray ? 2
              : p == widget::VerticalPlace::Bottom ? 3 : 0;
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"VerticalPlace", REG_DWORD, &v, sizeof(v));
}
bool LoadFarLeft() { return LoadBoolSetting(L"WidgetFarLeft", false); }
void SaveFarLeft(bool on) { SaveBoolSetting(L"WidgetFarLeft", on); }
bool LoadBeforeApps() { return LoadBoolSetting(L"WidgetBeforeApps", false); }
void SaveBeforeApps(bool on) { SaveBoolSetting(L"WidgetBeforeApps", on); }
bool LoadAfterApps() { return LoadBoolSetting(L"WidgetAfterApps", false); }
void SaveAfterApps(bool on) { SaveBoolSetting(L"WidgetAfterApps", on); }
bool LoadRingWhenCrowded() { return LoadBoolSetting(L"RingWhenCrowded", true); }
void SaveRingWhenCrowded(bool on) { SaveBoolSetting(L"RingWhenCrowded", on); }
// Signed, stored as a DWORD: negative moves the content up.
int LoadHeightOffset() {
    DWORD v = 0, sz = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"TaskbarOffsetY", RRF_RT_REG_DWORD, nullptr, &v, &sz) != ERROR_SUCCESS)
        return 0;
    return std::clamp((int)v, -40, 40);
}
void SaveHeightOffset(int px) {
    DWORD v = (DWORD)px;
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"TaskbarOffsetY", REG_DWORD, &v, sizeof(v));
}
bool LoadBrandColors() { return LoadBoolSetting(L"BrandColors", false); }
void SaveBrandColors(bool on) { SaveBoolSetting(L"BrandColors", on); }
bool LoadTrackSince() { return LoadBoolSetting(L"TrackSinceCharge", false); }
void SaveTrackSince(bool on) { SaveBoolSetting(L"TrackSinceCharge", on); }
bool LoadTrackAwake() { return LoadBoolSetting(L"TrackAwakeTime", false); }
void SaveTrackAwake(bool on) { SaveBoolSetting(L"TrackAwakeTime", on); }
bool LoadTrackEmpty() { return LoadBoolSetting(L"TrackTimeToEmpty", false); }
void SaveTrackEmpty(bool on) { SaveBoolSetting(L"TrackTimeToEmpty", on); }
DWORD LoadPollSeconds() {
    DWORD v = 60, sz = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"PollIntervalSeconds", RRF_RT_REG_DWORD, nullptr, &v, &sz);
    return std::clamp<DWORD>(v, 30, 24 * 60 * 60);
}
void SavePollSeconds(DWORD seconds) {
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"PollIntervalSeconds", REG_DWORD, &seconds, sizeof(seconds));
}

bool AutostartEnabled() {
    wchar_t buf[MAX_PATH * 2];
    DWORD sz = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ, nullptr, buf, &sz) != ERROR_SUCCESS) return false;
    return _wcsicmp(buf, (L"\"" + ExePath() + L"\"").c_str()) == 0;
}

void SetAutostart(bool on) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return;
    if (on) {
        std::wstring v = L"\"" + ExePath() + L"\"";
        RegSetValueExW(k, kRunValue, 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(k, kRunValue);
    }
    RegCloseKey(k);
}

// ---- icon rendering ---------------------------------------------------------------------------
// Draws the percentage as large digits with a small level bar underneath. GDI text is rendered
// white-on-black into a scratch bitmap and its brightness is used as the alpha channel, which
// gives smooth edges on the transparent icon.

struct Rgb { BYTE r, g, b; };

// deviceGlyph: `text` is a Segoe Fluent Icons / MDL2 glyph (tray device icons, PR #1632), drawn regular weight.
HICON RenderIcon(const std::wstring& text, int barPct, Rgb textColor, Rgb barColor, bool dim, bool deviceGlyph = false) {
    HWND taskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
    UINT dpi = taskbar ? GetDpiForWindow(taskbar) : 0;
    const int S = GetSystemMetricsForDpi(SM_CXSMICON, dpi ? dpi : GetDpiForSystem());
    const int barH = std::max(2, S / 8);
    const int textH = S - barH - 1;

    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    // scratch bitmap for the glyphs
    const int W = S * 3, H = S * 2;
    bi.bmiHeader.biWidth = W;
    bi.bmiHeader.biHeight = -H;
    void* sbits = nullptr;
    HBITMAP scratch = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &sbits, nullptr, 0);
    HGDIOBJ oldBmp = SelectObject(dc, scratch);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    auto* sp = static_cast<DWORD*>(sbits);

    int bx0 = 0, by0 = 0, bx1 = -1, by1 = -1;
    for (int fh = textH * 2; fh >= 6; fh--) {
        static const wchar_t* iconFace = [] {  // Segoe Fluent Icons on Windows 11, MDL2 Assets on Windows 10
            HDC probeDc = CreateCompatibleDC(nullptr);
            HFONT probe = CreateFontW(-16, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                      CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe Fluent Icons");
            HGDIOBJ old = SelectObject(probeDc, probe);
            wchar_t actual[LF_FACESIZE] = {};
            GetTextFaceW(probeDc, LF_FACESIZE, actual);
            SelectObject(probeDc, old);
            DeleteObject(probe);
            DeleteDC(probeDc);
            return _wcsicmp(actual, L"Segoe Fluent Icons") == 0 ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets";
        }();
        HFONT f = CreateFontW(-fh, 0, 0, 0, deviceGlyph ? FW_NORMAL : FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                              CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, deviceGlyph ? iconFace : L"Segoe UI");
        HGDIOBJ oldF = SelectObject(dc, f);
        SetTextCharacterExtra(dc, text.size() >= 3 ? -1 : 0);
        memset(sbits, 0, (size_t)W * H * 4);
        TextOutW(dc, 2, 0, text.c_str(), (int)text.size());
        GdiFlush();
        SelectObject(dc, oldF);
        DeleteObject(f);
        bx0 = W; by0 = H; bx1 = -1; by1 = -1;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
                if (sp[y * W + x] & 0xFF) { bx0 = std::min(bx0, x); bx1 = std::max(bx1, x); by0 = std::min(by0, y); by1 = std::max(by1, y); }
        if (bx1 < 0) break;
        if (bx1 - bx0 + 1 <= S && by1 - by0 + 1 <= textH) break;
    }

    // final icon bitmap
    bi.bmiHeader.biWidth = S;
    bi.bmiHeader.biHeight = -S;
    void* ibits = nullptr;
    HBITMAP color = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &ibits, nullptr, 0);
    auto* ip = static_cast<DWORD*>(ibits);
    memset(ip, 0, (size_t)S * S * 4);
    const int alphaScale = dim ? 140 : 255;
    auto put = [&](int x, int y, Rgb c, int a) {
        if (x < 0 || y < 0 || x >= S || y >= S || a <= 0) return;
        a = a * alphaScale / 255;
        ip[y * S + x] = ((DWORD)a << 24) | ((DWORD)c.r << 16) | ((DWORD)c.g << 8) | c.b;  // straight alpha
    };
    if (bx1 >= 0) {
        int gw = bx1 - bx0 + 1, gh = by1 - by0 + 1;
        int ox = (S - gw) / 2, oy = (textH - gh) / 2;
        for (int y = 0; y < gh; y++)
            for (int x = 0; x < gw; x++)
                put(ox + x, oy + y, textColor, sp[(by0 + y) * W + (bx0 + x)] & 0xFF);
    }
    // level bar: faint track + filled part
    int fill = barPct < 0 ? 0 : std::max(barPct > 0 ? 1 : 0, (barPct * S + 50) / 100);
    for (int y = S - barH; y < S; y++)
        for (int x = 0; x < S; x++) {
            if (x < fill) put(x, y, barColor, 255);
            else put(x, y, g_lightTaskbar ? Rgb{ 0, 0, 0 } : Rgb{ 255, 255, 255 }, 70);
        }

    SelectObject(dc, oldBmp);
    DeleteObject(scratch);
    DeleteDC(dc);

    HBITMAP mask = CreateBitmap(S, S, 1, 1, nullptr);
    {
        HDC mdc = CreateCompatibleDC(nullptr);
        HGDIOBJ o = SelectObject(mdc, mask);
        PatBlt(mdc, 0, 0, S, S, BLACKNESS);
        SelectObject(mdc, o);
        DeleteDC(mdc);
    }
    ICONINFO ii{ TRUE, 0, 0, mask, color };
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(mask);
    DeleteObject(color);
    return icon;
}

Rgb Foreground() { return g_lightTaskbar ? Rgb{ 0, 0, 0 } : Rgb{ 255, 255, 255 }; }

// The colour a device is drawn in: its own colour when one was chosen, else its brand colour (option).
struct DevColor {
    bool on = false;
    BrandColor dark{}, light{};  // for a dark / light taskbar
};

double Luminance(BrandColor c) {
    auto lin = [](int v) { double x = v / 255.0; return x <= 0.04045 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4); };
    return 0.2126 * lin(c.r) + 0.7152 * lin(c.g) + 0.0722 * lin(c.b);
}

// An own colour as picked, made readable where needed: lightened (toward white) until it has 3:1 contrast on
// a dark taskbar, darkened until it has 3:1 on a light one, like the built-in brand shades.
DevColor FromOwn(COLORREF c) {
    DevColor d;
    d.on = true;
    d.dark = d.light = { GetRValue(c), GetGValue(c), GetBValue(c) };
    for (int i = 0; i < 20 && Luminance(d.dark) < 0.142; i++)
        d.dark = { (unsigned char)(d.dark.r + (255 - d.dark.r) / 8 + 1), (unsigned char)(d.dark.g + (255 - d.dark.g) / 8 + 1),
                   (unsigned char)(d.dark.b + (255 - d.dark.b) / 8 + 1) };
    for (int i = 0; i < 20 && Luminance(d.light) > 0.265; i++)
        d.light = { (unsigned char)(d.light.r * 7 / 8), (unsigned char)(d.light.g * 7 / 8), (unsigned char)(d.light.b * 7 / 8) };
    return d;
}

DevColor ColorFor(const DeviceStatus& s) {
    COLORREF own;
    if (OwnColor(s.key, own)) return FromOwn(own);
    DevColor d;
    Accent a = g_brandColors ? BrandOf(s) : Accent::None;
    if (a == Accent::None) return d;
    d.on = true;
    d.dark = AccentColor(a, false);
    d.light = AccentColor(a, true);
    return d;
}

// glyph != 0: the device's symbol with the level as the bar, instead of the number (option, PR #1632).
HICON IconFor(int pct, bool charging, bool dim, const DevColor& color, wchar_t glyph = 0, int low = LOW_BATTERY,
              const std::wstring& label = {}) {
    Rgb fg = Foreground();
    BrandColor bc = g_lightTaskbar ? color.light : color.dark;
    Rgb bar = charging        ? Rgb{ 0, 170, 255 }
            : pct <= low      ? Rgb{ 232, 32, 48 }
            : pct <= 30       ? Rgb{ 255, 150, 0 }
            : color.on        ? Rgb{ bc.r, bc.g, bc.b }
                              : Rgb{ 30, 190, 90 };
    Rgb text = (!charging && pct >= 0 && pct <= low) ? Rgb{ 240, 50, 60 } : fg;
    if (glyph) return RenderIcon(std::wstring(1, glyph), pct, fg, bar, dim, true);
    std::wstring t = !label.empty() ? label : pct < 0 ? L"?" : std::to_wstring(pct);
    return RenderIcon(t, pct, text, bar, dim);
}

// ---- tray management --------------------------------------------------------------------------

void CopyTip(wchar_t* dst, size_t cap, const std::wstring& s) {
    wcsncpy(dst, s.c_str(), cap - 1);
    dst[cap - 1] = 0;
}

// "~40 min", "~1 h 20 min": rounded to 5 minutes, then to 10 above an hour (it is an estimate).
std::wstring ApproxMinutes(int mins) {
    if (mins < 60) return TF(L"~{minutes} min", { { L"minutes", std::to_wstring(std::max(5, (mins + 2) / 5 * 5)) } });
    int h = mins / 60, m = (mins % 60 + 5) / 10 * 10;
    if (m == 60) { h++; m = 0; }
    return m ? TF(L"~{hours} h {minutes} min", { { L"hours", std::to_wstring(h) }, { L"minutes", std::to_wstring(m) } })
             : TF(L"~{hours} h", { { L"hours", std::to_wstring(h) } });
}

// How old the last confirmed reading is (PR #2143), never counting failed polls.
std::wstring FreshnessText(const TrayEntry& e) {
    if (!e.lastReadingTick) return L"";
    ULONGLONG now = GetTickCount64(), age = reading_freshness::AgeMinutes(e.lastReadingTick, now);
    std::wstring ago = age == 0 ? std::wstring(T(L"just now"))
                     : age < 60 ? TF(L"{count} min ago", { { L"count", std::to_wstring(age) } })
                     : age < 1440 ? TF(L"{count} h ago", { { L"count", std::to_wstring(age / 60) } })
                                  : TF(L"{count} d ago", { { L"count", std::to_wstring(age / 1440) } });
    switch (reading_freshness::Classify(e.lastReadingTick, now, g_pollIntervalMs)) {
        case reading_freshness::State::Fresh: return TF(L"Last reading: {age}", { { L"age", ago } });
        case reading_freshness::State::Delayed: return TF(L"Delayed reading: {age}", { { L"age", ago } });
        case reading_freshness::State::Stale: return TF(L"Stale reading: {age}", { { L"age", ago } });
        default: return L"";
    }
}

bool IsStale(const TrayEntry& e) {
    return reading_freshness::Classify(e.lastReadingTick, GetTickCount64(), g_pollIntervalMs) ==
           reading_freshness::State::Stale;
}

// How a device is connected, worded the same way for every brand: "2.4 GHz receiver (Logitech)" instead of
// "Logitech receiver" next to another device's "2.4 GHz receiver". Display only; drivers keep their values.
std::wstring ConnectionText(const std::wstring& via) {
    for (const wchar_t* brand : { L"Logitech", L"Razer", L"Corsair" })
        if (via == std::wstring(brand) + L" receiver")
            return std::wstring(T(L"2.4 GHz receiver")) + L" (" + brand + L")";
    if (via == L"2.4 GHz dongle") return T(L"2.4 GHz receiver");
    return T(via);
}

// The battery-tracking details ("1 min since charge", "~0 min awake", "Last reading: 1 min ago"), each on
// its own, for the device's submenu. The time to empty stays on the device line itself.
std::vector<std::wstring> TrackingLines(const TrayEntry& e) {
    std::vector<std::wstring> out;
    const auto& s = e.st;
    if (!s.connected) return out;
    const ChargeRecord& c = e.chargeRecord;
    if (c.since && !s.charging && !s.full) {
        ULONGLONG now = NowSec(), age = now > c.since ? now - c.since : 0;
        if (g_trackSince) out.push_back(TF(L"{time} since charge", { { L"time", Duration(age) } }));
        if (g_trackAwake) out.push_back(TF(L"~{time} awake", { { L"time", Duration(c.awakeSec) } }));
    }
    if (e.lastReadingTick) out.push_back(FreshnessText(e));
    return out;
}

// brief: the level and charging state only (the menu's device line); the tracking details go in its submenu.
std::wstring StatusText(const TrayEntry& e, bool brief = false) {
    const auto& s = e.st;
    if (!s.connected) {
        std::wstring off = T(L"off / not connected");
        if (e.lastReadingTick) off += L", " + FreshnessText(e);
        return off;
    }
    std::wstring t;
    if (!s.levelText.empty() && s.percent >= 0) t = T(s.levelText);
    else if (s.percent >= 0) t = std::to_wstring(s.percent) + L"%";
    else if (e.lastPct >= 0) t = TF(L"{percent}% (last known)", { { L"percent", std::to_wstring(e.lastPct) } });
    else t = T(L"unknown");
    if (!s.detail.empty() && s.percent >= 0) t += L" (" + s.detail + L")";
    if (s.full || (s.charging && s.percent >= 100)) t += std::wstring(L", ") + T(L"fully charged");
    else if (int mins = s.charging ? charge::MinutesToFull(e.charge, (int64_t)time(nullptr)) : -1; mins > 0)
        t += std::wstring(L", ") + T(L"charging") + L", " + TF(L"full in {time}", { { L"time", ApproxMinutes(mins) } });
    else if (s.charging) t += std::wstring(L", ") + T(L"charging");
    if (s.asleep) t += std::wstring(L", ") + T(L"asleep");
    if (!s.note.empty() && s.percent < 0) t += std::wstring(L", ") + T(s.note);
    if (brief) {
        if (g_trackEmpty && g_recordHistory && !device_prefs::BatteryOnly(s.key) && !s.charging && !s.full) {
            std::wstring left = battery_history::TimeToEmpty(s.key);
            if (!left.empty()) t += L", " + TF(L"{time} to empty", { { L"time", left } });
        }
        return t;
    }
    const ChargeRecord& c = e.chargeRecord;
    if (c.since && !s.charging && !s.full) {
        ULONGLONG now = NowSec(), age = now > c.since ? now - c.since : 0;
        if (g_trackSince) t += L", " + TF(L"{time} since charge", { { L"time", Duration(age) } });
        if (g_trackAwake) t += L", " + TF(L"~{time} awake", { { L"time", Duration(c.awakeSec) } });
    }
    if (g_trackEmpty && g_recordHistory && !device_prefs::BatteryOnly(s.key) && !s.charging && !s.full) {
        std::wstring left = battery_history::TimeToEmpty(s.key);  // the "Battery history" estimate
        if (!left.empty()) t += L", " + TF(L"{time} to empty", { { L"time", left } });
    }
    if (e.lastReadingTick) t += L", " + FreshnessText(e);
    return t;
}

void TraySetVersion(UINT uid) {
    NOTIFYICONDATAW nid{ sizeof(nid) };
    nid.hWnd = g_hwnd;
    nid.uID = uid;
    nid.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &nid);
}

bool TrayCall(DWORD msg, UINT uid, HICON icon, const std::wstring& tip, const wchar_t* infoTitle = nullptr,
              const std::wstring& info = L"", DWORD infoFlags = NIIF_WARNING) {
    NOTIFYICONDATAW nid{ sizeof(nid) };
    nid.hWnd = g_hwnd;
    nid.uID = uid;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = WM_TRAY;
    nid.hIcon = icon;
    CopyTip(nid.szTip, ARRAYSIZE(nid.szTip), tip);
    if (infoTitle) {
        nid.uFlags |= NIF_INFO;
        CopyTip(nid.szInfoTitle, ARRAYSIZE(nid.szInfoTitle), infoTitle);
        CopyTip(nid.szInfo, ARRAYSIZE(nid.szInfo), info);
        nid.dwInfoFlags = infoFlags;
    }
    bool ok = Shell_NotifyIconW(msg, &nid) != FALSE;
    if (ok && msg == NIM_ADD) TraySetVersion(uid);
    return ok;
}

// Adds or updates a tray icon; returns whether the shell has it. While Explorer is busy (e.g. at sign-in)
// NIM_ADD can time out and report failure although the icon was added, and NIM_MODIFY fails for an icon
// the shell no longer has, so each one falls back to the other.
bool TrayShow(bool added, UINT uid, HICON icon, const std::wstring& tip, const wchar_t* infoTitle = nullptr,
              const std::wstring& info = L"", DWORD infoFlags = NIIF_WARNING) {
    if (TrayCall(added ? NIM_MODIFY : NIM_ADD, uid, icon, tip, infoTitle, info, infoFlags)) return true;
    if (!TrayCall(added ? NIM_ADD : NIM_MODIFY, uid, icon, tip, infoTitle, info, infoFlags)) return false;
    if (!added) TraySetVersion(uid);
    return true;
}

void TrayDelete(UINT uid) {
    NOTIFYICONDATAW nid{ sizeof(nid) };
    nid.hWnd = g_hwnd;
    nid.uID = uid;
    Shell_NotifyIconW(NIM_DELETE, &nid);
}

void ShowNotification(TrayEntry& e, const std::wstring& title, const std::wstring& message) {
    if (!g_useWidget && e.added) {
        TrayCall(NIM_MODIFY, e.uid, e.icon, DisplayName(e) + L"\n" + StatusText(e), title.c_str(), message);
        return;
    }
    // Windows notification balloons need a tray icon. Keep a temporary one in widget mode
    // long enough for the shell to display the notification, then remove it.
    if (!g_placeholderIcon) g_placeholderIcon = RenderIcon(L"-", -1, Foreground(), Foreground(), true);
    g_alertIconAdded =
        TrayShow(g_alertIconAdded, ALERT_ICON_ID, g_placeholderIcon, L"KJ-BatteryHub", title.c_str(), message);
    if (g_alertIconAdded) SetTimer(g_hwnd, TIMER_ALERT_ICON, 60 * 1000, nullptr);
}

void ShowBatteryAlert(TrayEntry& e, alerts::LowAlert level) {
    const wchar_t* title = level == alerts::LowAlert::Emergency ? L"Battery almost empty"
                         : level == alerts::LowAlert::Critical  ? L"Battery critically low"
                                                                : L"Low battery";
    const wchar_t* text = level == alerts::LowAlert::Emergency ? L"{name} is at {percent}%. Charge it now."
                                                               : L"{name} is at {percent}%";
    ShowNotification(e, T(title), TF(text, { { L"name", DisplayName(e) }, { L"percent", std::to_wstring(e.st.percent) } }));
}

void ShowChargedAlert(TrayEntry& e) {
    ShowNotification(e, T(L"Fully charged"), TF(L"{name} is fully charged.", { { L"name", DisplayName(e) } }));
}

// A notice that belongs to no device (headset settings): shown on the short-lived notification icon, like
// widget-mode alerts, so it works in both display modes. Quiet: no chime.
void ShowAppNotice(const std::wstring& title, const std::wstring& message) {
    if (!g_placeholderIcon) g_placeholderIcon = RenderIcon(L"-", -1, Foreground(), Foreground(), true);
    g_alertIconAdded = TrayShow(g_alertIconAdded, ALERT_ICON_ID, g_placeholderIcon, L"KJ-BatteryHub", title.c_str(), message,
                                NIIF_INFO | NIIF_NOSOUND);
    if (g_alertIconAdded) SetTimer(g_hwnd, TIMER_ALERT_ICON, 60 * 1000, nullptr);
}

void ShowChargeLimitAlert(TrayEntry& e) {
    ShowNotification(e, T(L"You can unplug it"),
                     TF(L"{name} is charged to {percent}%. Stopping around here helps the battery last longer.",
                        { { L"name", DisplayName(e) }, { L"percent", std::to_wstring(e.st.percent) } }));
}

// The time-to-empty estimate says the device will not last the next 12 hours: once per discharge.
void ShowShortRuntimeAlert(TrayEntry& e, const std::wstring& left) {
    ShowNotification(e, T(L"Charge today"), TF(L"{name} may run out in {time}", { { L"name", DisplayName(e) }, { L"time", left } }));
}

void UpdatePlaceholder() {
    if (g_useWidget && !g_emptyToTray) {
        if (g_placeholder) { TrayDelete(PLACEHOLDER_ID); g_placeholder = false; }
        return;
    }
    bool any = false;
    for (auto& [k, e] : g_entries) any |= e.added;
    if (!any && !g_placeholder) {
        if (!g_placeholderIcon) g_placeholderIcon = RenderIcon(L"-", -1, Foreground(), Foreground(), true);
        g_placeholder = TrayShow(false, PLACEHOLDER_ID, g_placeholderIcon,
                                 std::wstring(L"KJ-BatteryHub\n") + T(L"No devices with battery info found"));
    } else if (any && g_placeholder) {
        TrayDelete(PLACEHOLDER_ID);
        g_placeholder = false;
    }
}

void ApplyEntry(TrayEntry& e) {
    const auto& s = e.st;
    bool visible = !g_useWidget && !IsEntryHidden(e) && (s.connected || g_showDisconnectedDevices);
    if (!visible) {
        if (e.added) { TrayDelete(e.uid); e.added = false; }
        return;
    }
    // Never display an old percentage as a live reading for an explicitly offline device.
    int shown = !s.connected ? -1 : (s.percent >= 0 ? s.percent : e.lastPct);
    bool dim = ShouldDim(s) || IsStale(e);  // a stale reading is not shown as live (PR #2143)
    // Fully charged on power: the normal green bar instead of the blue charging one.
    bool charging = s.connected && !s.asleep && s.charging && !s.full && shown < 100;
    DevColor color = ColorFor(s);
    const BrandColor& sc = g_lightTaskbar ? color.light : color.dark;
    const int warn = device_prefs::WarnLevel(s.key);
    // A coarse level ("Full", "Medium") is drawn as its first letter, never as a made-up number.
    const std::wstring label = s.connected && s.percent >= 0 ? coarse_level::IconLabel(T(s.levelText)) : std::wstring();
    std::wstring sig = L"w" + std::to_wstring(warn) + L"|" + std::to_wstring(shown) + label + (charging ? L"c" : L"") + (dim ? L"d" : L"") + (g_lightTaskbar ? L"l" : L"k") +
                       (color.on ? L"a" + std::to_wstring((sc.r << 16) | (sc.g << 8) | sc.b) : L"") +
                       (s.connected ? L"|on" : L"|off") +
                       (g_trayDeviceIcons ? L"|g" + std::to_wstring((int)s.kind) + (s.via == L"Bluetooth" ? L"b" : L"") : L"");
    if (sig != e.iconSig || !e.icon) {
        if (e.icon) DestroyIcon(e.icon);
        e.icon = s.connected ? IconFor(shown, charging, dim, color,
                                       g_trayDeviceIcons ? widget::DeviceGlyph(s.kind, s.via == L"Bluetooth") : 0, warn, label)
                             : RenderIcon(L"\u00D7", -1, Foreground(), Foreground(), true);
        e.iconSig = sig;
    }
    std::wstring tip = DisplayName(e) + L"\n" + StatusText(e);

    e.added = TrayShow(e.added, e.uid, e.icon, tip);
}

int KindOrder(DeviceKind k) {  // default order: headset first, then mouse, ...
    switch (k) {
        case DeviceKind::Headset:  return 0;
        case DeviceKind::Mouse:    return 1;
        case DeviceKind::Keyboard: return 2;
        case DeviceKind::Gamepad:  return 3;
        case DeviceKind::Phone:    return 4;
        default:                   return 5;
    }
}

bool IsShown(const TrayEntry& e) { return (e.st.connected || g_showDisconnectedDevices) && !IsEntryHidden(e); }

// Entries in left-to-right order: the user's order first, then the rest by type and name. Works the
// same for every kind of device (receivers, Bluetooth, controllers, HeadsetControl) as it only uses
// the device key.
std::vector<TrayEntry*> OrderedEntries(bool shownOnly) {
    std::vector<TrayEntry*> list;
    for (auto& [k, e] : g_entries)
        if (!shownOnly || IsShown(e)) list.push_back(&e);
    auto rank = [](const TrayEntry* e) {
        auto it = std::find(g_order.begin(), g_order.end(), e->st.key);
        return it == g_order.end() ? INT_MAX : (int)(it - g_order.begin());
    };
    std::stable_sort(list.begin(), list.end(), [&](const TrayEntry* a, const TrayEntry* b) {
        int ra = rank(a), rb = rank(b);
        if (ra != rb) return ra < rb;
        int ka = KindOrder(a->st.kind), kb = KindOrder(b->st.kind);
        if (ka != kb) return ka < kb;
        return DisplayName(*a) != DisplayName(*b) ? DisplayName(*a) < DisplayName(*b) : a->st.key < b->st.key;  // same name: keep a fixed order
    });
    return list;
}

void UpdateStatusSnapshot();

// Which mark the strip shows for a connection: 1 2.4 GHz receiver, 2 Bluetooth, 3 USB cable, 0 none.
int ConnectionKind(const std::wstring& via) {
    if (via == L"Bluetooth") return 2;
    if (via == L"USB cable" || via == L"USB base station") return 3;
    if (via.find(L"receiver") != std::wstring::npos || via.find(L"dongle") != std::wstring::npos || via.rfind(L"2.4 GHz", 0) == 0 ||
        via == L"Wireless adapter" || via == L"Base station")
        return 1;
    return 0;
}

// The strip's items for the devices shown on the taskbar, and the plain-text summary for its tooltip.
std::vector<WidgetItem> WidgetItems(std::wstring& tip) {
    std::vector<TrayEntry*> list = OrderedEntries(true);
    // Two devices of one kind share an icon: give each a tiny caption so they can be told apart.
    std::vector<LabelInput> labelIn;
    for (auto* e : list) labelIn.push_back({ e->st.kind, DisplayName(*e) });
    std::vector<std::wstring> labels = ShortLabels(labelIn, 3);
    std::vector<WidgetItem> items;
    for (auto* e : list) {
        WidgetItem it;
        it.key = e->st.key;
        it.kind = e->st.kind;
        bool offline = !e->st.connected;
        const device_prefs::Prefs* prefs = device_prefs::Find(e->st.key);
        const bool batteryOnly = prefs && prefs->batteryOnly;
        it.percent = offline ? -1 : (e->st.percent >= 0 ? e->st.percent : e->lastPct);
        if (offline) it.text = L"\u00D7";  // clear status, not a stale percentage
        else if (e->st.percent >= 0) {
            // Never present a prediction as a live measurement for asleep, charging or full devices.
            if (g_runtimeWidget && g_recordHistory && !batteryOnly && !e->st.asleep &&
                !e->st.charging && !e->st.full)
                it.text = battery_history::EstimatedRuntimeText(e->st.key);
            // Insufficient, stale or otherwise unavailable estimates keep the normal battery readout.
            if (it.text.empty()) it.text = T(e->st.levelText);
        }
        it.charging = !offline && !e->st.asleep && e->st.charging;
        it.full = !offline && (e->st.full || (e->st.charging && it.percent >= 100));
        it.dim = ShouldDim(e->st) || IsStale(*e);
        it.low = !offline && !it.charging && it.percent >= 0 && it.percent <= device_prefs::WarnLevel(e->st.key);
        it.bluetooth = e->st.via == L"Bluetooth";
        it.wirelessLink = !offline && e->st.via.rfind(L"2.4 GHz", 0) == 0;
        it.link = offline ? 0 : ConnectionKind(e->st.via);
        if (prefs) it.iconFile = prefs->icon;
        it.label = labels[items.size()];
        {
            DevColor c = ColorFor(e->st);
            it.colored = c.on;
            it.dark = c.dark;
            it.light = c.light;
        }
        it.name = DisplayName(*e);
        {   // the card shows the level in large type already: here only the state, e.g. "Charging", "Asleep"
            std::vector<std::wstring> parts;
            if (offline) parts.push_back(T(L"off / not connected"));
            else {
                if (!e->st.detail.empty() && e->st.percent >= 0) parts.push_back(e->st.detail);
                if (it.full) parts.push_back(T(L"fully charged"));
                else if (it.charging) parts.push_back(T(L"charging"));
                if (e->st.asleep) parts.push_back(T(L"asleep"));
            }
            for (const auto& p : parts) it.status += (it.status.empty() ? L"" : L", ") + p;
            if (!it.status.empty()) it.status[0] = towupper(it.status[0]);
        }
        if (!offline && !e->st.charging && !batteryOnly) {
            it.hoursLeft = battery_history::HoursRemaining(e->st.key);
            it.hoursLeftText = battery_history::RemainingText(e->st.key);
            if (it.hoursLeft < 0) {  // not enough for the estimate yet: a rough one, marked as approximate
                it.hoursLeft = battery_history::RoughHoursRemaining(e->st.key);
                if (it.hoursLeft >= 0)
                    it.hoursLeftText = TF(L"{time} (approx.)", { { L"time", battery_history::FormatHours(it.hoursLeft) } });
            }
            if (!it.hoursLeftText.empty()) it.info.push_back(std::wstring(T(L"Estimated time to empty")) + L": " + it.hoursLeftText);
        }
        if (const ChargeRecord& c = e->chargeRecord; !offline && c.since && !e->st.charging && !e->st.full) {
            ULONGLONG now = NowSec(), age = now > c.since ? now - c.since : 0;
            if (g_trackSince) it.info.push_back(std::wstring(T(L"Time since charge")) + L": " + Duration(age));
            if (g_trackAwake) it.info.push_back(std::wstring(T(L"Awake time (rough)")) + L": ~" + Duration(c.awakeSec));
        }
        if (!e->st.via.empty() && e->st.via != L"demo") it.info.push_back(ConnectionText(e->st.via));
        if (g_clickHistory) it.info.push_back(T(L"Click for full history"));
        if (g_hoverCard && g_hoverChart && g_recordHistory && !batteryOnly)
            for (const auto& pt : battery_history::Recent(e->st.key, g_cardChartDays * 24)) it.trend.push_back({ pt.secondsAgo, pt.percent });
        items.push_back(it);
        if (!tip.empty()) tip += L"\n";
        tip += DisplayName(*e) + L": " + StatusText(*e);
    }
    if (tip.empty()) tip = std::wstring(L"KJ-BatteryHub: ") + T(L"No devices with battery info found");
    return items;
}

// `--strip-shot <file.bmp>` (with --demo): the strip with a headset and a mouse, as in the README picture.
bool SaveStripShot(const std::wstring& path) {
    std::wstring tip;
    std::vector<WidgetItem> all = WidgetItems(tip), pick;
    for (DeviceKind want : { DeviceKind::Headset, DeviceKind::Mouse })
        for (const auto& it : all)
            if (it.kind == want && !it.charging && !it.low && !it.dim && it.percent > 0 && it.percent < 100) {
                pick.push_back(it);
                break;
            }
    if (pick.empty()) pick = all;
    else
        for (auto& it : pick) it.label.clear();  // captions only tell apart two shown devices of one kind
    return widget::SaveStripShot(pick, 192, path);
}

void UpdateWidget() {
    if (!g_useWidget || !widget::Alive()) return;  // not alive while the strip is swapped for the tray
    std::wstring tip;
    std::vector<WidgetItem> items = WidgetItems(tip);
    widget::SetItems(items, tip);
    UpdateStatusSnapshot();
}

// %LOCALAPPDATA%\KJ-BatteryHub\status.json for external tools (PR #378: YASB, Rainmeter, scripts): the
// devices the widget shows, in its order and with its hiding rules, rewritten whenever they change and
// deleted on exit. Its document format is its own (see docs/yasb.md); `--json` keeps its array format.
StatusDevice ToStatus(const DeviceStatus& s, int lastPct) {
    StatusDevice d;
    d.key = s.key;
    d.name = s.name;
    d.via = s.via;
    d.detail = s.detail;
    d.levelText = s.levelText;
    d.kind = s.kind;
    d.percent = s.percent;
    d.lastPct = lastPct;
    d.millivolts = s.millivolts;
    d.charging = s.charging;
    d.asleep = s.asleep;
    d.connected = s.connected;
    return d;
}

void UpdateStatusSnapshot() {
    if (g_demo) return;
    std::vector<StatusDevice> devices;
    for (auto* e : OrderedEntries(true)) devices.push_back(ToStatus(e->st, e->lastPct));
    WriteStatusSnapshot(devices, "snapshot", LOW_BATTERY);
}

void Reconcile();

// Last percentage read while NOT charging, per device name (the name, not the key: a device moved
// from its receiver to a cable gets a new key). Some devices restart their charge estimate when a
// cable goes in -- a Logitech G502 X reports ~50% at first and only reaches its real 70-something
// after a while -- but a battery does not drop while charging, so until the reading catches up the
// last value from before charging is shown.
struct IdleReading { int pct; ULONGLONG at; };
std::map<std::wstring, IdleReading> g_idlePct;
constexpr ULONGLONG kIdlePctMaxAgeMs = 12ull * 60 * 60 * 1000;

void SmoothCharging(DeviceStatus& s) {
    if (s.percent < 0 || s.name.empty() || s.name.find(L"wireless device") != std::wstring::npos) return;
    ULONGLONG now = GetTickCount64();
    if (!s.charging) {
        g_idlePct[s.name] = { s.percent, now };
        return;
    }
    auto it = g_idlePct.find(s.name);
    if (it == g_idlePct.end() || now - it->second.at > kIdlePctMaxAgeMs) return;
    if (s.percent < it->second.pct) {
        s.percent = it->second.pct;
        s.levelText.clear();
    } else {
        g_idlePct.erase(it);  // caught up: the device's own reading is trusted again
    }
}

// ---- per-device data: two connections of one device, battery only, reset ----------------------------------

bool g_prefsDirty = false;

// The key a connection is shown under: its own, or the device it was joined to (one step; joins never chain).
std::wstring JoinTarget(const std::wstring& key) {
    const device_prefs::Prefs* p = device_prefs::Find(key);
    return p && !p->joinTo.empty() && p->joinTo != key ? p->joinTo : key;
}

// Connections joined to `key`.
std::vector<std::wstring> JoinedTo(const std::wstring& key) {
    std::vector<std::wstring> out;
    for (const auto& [k, p] : device_prefs::All())
        if (p.joinTo == key && k != key) out.push_back(k);
    return out;
}

// Remembers a device's name (hourly last-seen time too), which names a joined device while only its other
// connection answers.
void NoteSeen(const DeviceStatus& s) {
    long long now = (long long)time(nullptr);
    auto& p = device_prefs::Get(s.key);
    if (now - p.lastSeen >= 3600) {
        p.lastSeen = now;
        g_prefsDirty = true;
    }
    std::wstring name = s.name;
    name.erase(std::remove_if(name.begin(), name.end(), [](wchar_t c) { return c == L'\t' || c == L'\r' || c == L'\n'; }), name.end());
    if (!name.empty() && p.extra[L"name"] != name) {
        p.extra[L"name"] = name;
        g_prefsDirty = true;
    }
}

// Two connections of one device (e.g. a keyboard's Bluetooth and 2.4 GHz) are shown as one: every reading of a
// joined connection is listed under the device it was joined to, and when both answer, one reading wins (the more
// complete one; never an average). They share one history, settings and statistics from then on.
void JoinConnections(std::vector<DeviceStatus>& results) {
    std::map<std::wstring, size_t> best;  // target key -> index of the winning reading
    auto score = [](const DeviceStatus& s) { return !s.connected ? 0 : s.percent < 0 ? 1 : s.asleep ? 2 : 3; };
    std::vector<bool> keep(results.size(), true), own(results.size(), true);
    for (size_t i = 0; i < results.size(); i++) {
        std::wstring target = JoinTarget(results[i].key);
        own[i] = target == results[i].key;
        results[i].key = target;
        auto it = best.find(target);
        if (it == best.end()) { best[target] = i; continue; }
        size_t j = it->second;
        int si = score(results[i]), sj = score(results[j]);
        bool iWins = si != sj ? si > sj : (own[i] != own[j] ? (bool)own[i] : results[i].charging && !results[j].charging);
        if (iWins) {
            keep[j] = false;
            it->second = i;
        } else {
            keep[i] = false;
        }
    }
    std::vector<DeviceStatus> out;
    for (size_t i = 0; i < results.size(); i++) {
        if (!keep[i]) continue;
        if (!own[i]) {  // the kept device's own name while only the other connection answers
            const device_prefs::Prefs* p = device_prefs::Find(results[i].key);
            if (p) {
                auto n = p->extra.find(L"name");
                if (n != p->extra.end() && !n->second.empty()) results[i].name = n->second;
            }
        }
        out.push_back(std::move(results[i]));
    }
    results = std::move(out);
}

void DeleteTrackerRecord(const std::wstring& key) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kTrackerKey, 0, KEY_SET_VALUE, &k) == ERROR_SUCCESS) {
        RegDeleteValueW(k, key.c_str());
        RegCloseKey(k);
    }
}

// Deletes a device's recorded readings, charging sessions and battery-tracking record.
void ClearMeasurements(const std::wstring& key) {
    battery_history::ClearDevice(key);
    battery_intelligence::ClearChargingHistory(key);
    DeleteTrackerRecord(key);
    auto it = g_entries.find(key);
    if (it != g_entries.end()) {
        it->second.charge = charge::Tracker{};
        it->second.chargeRecord = ChargeRecord{};
    }
}

void SavePrefsIfDirty() {
    if (!g_prefsDirty || g_demo) return;
    device_prefs::Save();
    g_prefsDirty = false;
}

void OnResults(std::vector<DeviceStatus>& results) {
    if (dashboard::IsOpen()) dashboard::UpdateDevices(results, battery_history::GetStore());
    g_unsupported.clear();
    results.erase(std::remove_if(results.begin(), results.end(), [](const DeviceStatus& s) {
                      if (s.unsupported) g_unsupported.push_back(s.name);
                      return s.unsupported;
                  }), results.end());
    for (auto& s : results) SmoothCharging(s);
    if (!g_demo) for (const auto& s : results) NoteSeen(s);  // every connection, before joined ones take another key
    JoinConnections(results);
    std::map<std::wstring, bool> seen;
    ULONGLONG tick = GetTickCount64();
    ULONGLONG sampleMs = g_lastPollTick ? std::min<ULONGLONG>(tick - g_lastPollTick, g_pollIntervalMs) : 0;
    g_lastPollTick = tick;
    for (auto& s : results) {
        auto& e = g_entries[s.key];
        if (!e.uid) e.uid = StableId(s.key);
        const int previousPercent = e.st.connected && !e.st.asleep ? e.st.percent : -1;  // the last fresh reading
        e.st = s;
        if (s.percent >= 0) e.lastPct = s.percent;
        if (reading_freshness::Confirmed(s.percent, s.connected, s.asleep)) e.lastReadingTick = GetTickCount64();
        e.lastSeen = GetTickCount64();
        e.missStreak = 0;
        seen[s.key] = true;
        // Evaluate even in widget mode: ApplyEntry only manages tray icons.
        // Alert latches are kept by stable device key even if the driver briefly stops reporting it.
        alerts::LowLatch& latch = g_alertLatches[s.key];
        alerts::LowAlert low = IsHidden(s.key) ? alerts::LowAlert::None
                             : alerts::EvaluateLow(s, alerts::EffectiveThreshold(g_alertOverrides, s.key), latch, g_tieredAlerts);
        e.lowWarned = latch.low;
        bool notify = low != alerts::LowAlert::None;
        if (g_alertLatches.size() > 256) g_alertLatches.erase(g_alertLatches.begin());
        bool charged = g_chargedAlert && !IsHidden(s.key) && alerts::ShouldNotifyCharged(s, previousPercent, e.chargedWarned);
        const bool batteryOnly = device_prefs::BatteryOnly(s.key);  // nothing recorded or worked out for it
        if (g_recordHistory && !batteryOnly && s.connected && !s.asleep && s.percent >= 0)
            battery_history::Observe(s.key, s.percent, s.charging);
        if (g_recordHistory && !batteryOnly && !g_demo) battery_intelligence::ObserveDevice(s, (int64_t)time(nullptr));  // charging sessions (PR #3946)
        bool limit = !IsHidden(s.key) && alerts::ShouldNotifyChargeLimit(s, g_chargeLimit, previousPercent, e.limitWarned);
        if (s.connected && !s.asleep && !batteryOnly) charge::Observe(e.charge, s.charging, s.percent, (int64_t)time(nullptr));
        bool shortRuntime = false;
        std::wstring left;
        if (g_shortRuntimeAlert && !batteryOnly && !notify && !IsHidden(s.key) && s.connected && !s.asleep && s.percent >= 0) {
            int threshold = alerts::EffectiveThreshold(g_alertOverrides, s.key);
            double hours = s.charging ? -1 : battery_history::HoursRemaining(s.key);
            if (threshold != alerts::kDisabled &&
                charge::ShouldWarnShortRuntime(hours, s.charging, s.percent, threshold, e.shortWarned)) {
                shortRuntime = true;
                left = battery_history::RemainingText(s.key);
            }
        } else if (s.charging) {
            e.shortWarned = false;
        }
        if (!g_demo && !batteryOnly && (g_trackSince || g_trackAwake)) TrackCharge(e, s, sampleMs);
        ApplyEntry(e);
        if (notify) ShowBatteryAlert(e, low);
        else if (charged) ShowChargedAlert(e);
        else if (limit) ShowChargeLimitAlert(e);
        else if (shortRuntime && !left.empty()) ShowShortRuntimeAlert(e, left);
    }
    // Devices answering right now, by name: a device plugged in by cable (or on Bluetooth) also
    // has an entry from its receiver, which stops answering then. Generic names are not matched.
    std::set<std::wstring> liveNames;
    for (auto& s : results)
        if (s.connected && !s.asleep && s.percent >= 0 && s.name.find(L"wireless device") == std::wstring::npos)
            liveNames.insert(s.name);
    for (auto it = g_entries.begin(); it != g_entries.end();) {
        auto& e = it->second;
        // Some receivers drop sleeping devices from the link; keep showing the last value for a while
        // (at least two poll intervals), unless the same device is answering another way (then that one
        // is the current value).
        bool inGrace = !seen.count(it->first) && e.st.graceSec > 0 && e.st.connected &&
                       GetTickCount64() - e.lastSeen <
                           std::max<ULONGLONG>((ULONGLONG)e.st.graceSec * 1000, 2ULL * g_pollIntervalMs) &&
                       !liveNames.count(e.st.name);
        if (inGrace) {
            // One missed answer is usually a receiver busy with input reports, not a sleeping device:
            // keep the value solid and only dim it from the second missed poll on (PR #303).
            if (++e.missStreak >= 2) {
                e.st.percent = -1;
                e.st.asleep = true;
            }
            ApplyEntry(e);
        }
        if (!seen.count(it->first) && !inGrace) {
            if (it->second.added) TrayDelete(it->second.uid);
            if (it->second.icon) DestroyIcon(it->second.icon);
            it = g_entries.erase(it);
        } else {
            ++it;
        }
    }
    {
        wchar_t buf[32] = {};
        if (GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, nullptr, nullptr, buf, 32)) g_updatedAt = buf;
    }
    if (!g_panelShots.empty() || !g_stripShot.empty()) {  // --panel-shots / --strip-shot: draw, then quit
        if (!g_panelShots.empty()) panel::SaveShots(g_panelShots);
        if (!g_stripShot.empty()) SaveStripShot(g_stripShot);
        DestroyWindow(g_hwnd);
        return;
    }
    SavePrefsIfDirty();
    Reconcile();  // react to the new device list now, not at the next timer tick
    UpdatePlaceholder();
    UpdateWidget();
    panel::Update();
    memory_trim::Soon();  // the poll (HID, Bluetooth, drivers) is done: give its pages back until the next one
}

bool NothingShown() {
    for (const auto& [k, e] : g_entries)
        if (IsShown(e)) return false;
    return true;
}

// Makes the actual display match the chosen mode; falls back to tray icons if the taskbar
// widget cannot be created (e.g. Explorer not ready yet). Called once a second.
// With "Move to tray when no devices" the strip gives way to the tray placeholder while nothing is shown.
void Reconcile() {
    // Taskbar mode, option on, nothing to show: the strip is replaced by the tray placeholder.
    bool emptyToTray = g_wantWidget && g_trayWhenEmpty && NothingShown();
    bool wasAlive = widget::Alive();
    // Keep, create or remove the strip.
    bool alive = g_wantWidget && !emptyToTray && wasAlive;
    if (g_wantWidget && !emptyToTray && !alive) alive = widget::Create(g_inst, g_hwnd, WM_WIDGET_CLICK, g_lightTaskbar);
    if (!g_wantWidget || emptyToTray) widget::Destroy();
    // Stays in widget mode while swapped, so device icons are not added to the tray in between.
    bool useWidget = alive || emptyToTray;
    bool changed = useWidget != g_useWidget || emptyToTray != g_emptyToTray;
    g_useWidget = useWidget;
    g_emptyToTray = emptyToTray;
    // Refresh after a change, or when the strip was just re-created.
    if (changed || (alive && !wasAlive)) {
        for (auto& [k, e] : g_entries) ApplyEntry(e);
        UpdatePlaceholder();
        UpdateWidget();
    } else if (g_useWidget) {
        widget::Reposition();
    } else {
        // Retry tray icons whose NIM_ADD failed while the shell notification area was starting.
        bool anyAdded = false;
        for (auto& [k, e] : g_entries) {
            if (!e.added && IsShown(e)) ApplyEntry(e);
            anyAdded |= e.added;
        }
        if (anyAdded == g_placeholder) UpdatePlaceholder();
    }
}

void SetMode(bool useWidget) {
    g_wantWidget = useWidget;
    SaveWidgetMode(useWidget);
    Reconcile();
}

void SetWidgetBackground(bool on) {
    g_widgetBackground = on;
    SaveWidgetBackground(on);
    widget::SetBackground(on);
}

void SetKeepMouseLastKnown(bool on) {
    g_keepMouseLastKnown = on;
    SaveBoolSetting(L"KeepMouseLastKnown", on);
    for (auto& [k, e] : g_entries) ApplyEntry(e);
    UpdatePlaceholder();
    UpdateWidget();
}

void SetHideLastKnown(bool on) {
    g_hideLastKnown = on;
    SaveHideLastKnown(on);
    for (auto& [k, e] : g_entries) ApplyEntry(e);
    UpdatePlaceholder();
    UpdateWidget();
}

void SetTrayWhenEmpty(bool on) {
    g_trayWhenEmpty = on;
    SaveTrayWhenEmpty(on);
    Reconcile();
}

void SetShowDisconnectedDevices(bool on) {
    g_showDisconnectedDevices = on;
    SaveShowDisconnectedDevices(on);
    for (auto& [k, e] : g_entries) ApplyEntry(e);
    UpdatePlaceholder();
    UpdateWidget();
}

void SetDimSleeping(bool on) {
    g_dimSleeping = on;
    SaveDimSleeping(on);
    for (auto& [k, e] : g_entries) ApplyEntry(e);
    UpdateWidget();
}

void ReAddAll() {
    g_placeholder = false;
    for (auto& [k, e] : g_entries) { e.added = false; ApplyEntry(e); }
    UpdatePlaceholder();
}

// Switches the UI language ("" = follow Windows) and redraws everything that shows text.
void SetLanguage(const std::wstring& code);

void RedrawAll() {
    if (g_alertIconAdded) {  // alert icon shares the placeholder's HICON
        KillTimer(g_hwnd, TIMER_ALERT_ICON);
        TrayDelete(ALERT_ICON_ID);
        g_alertIconAdded = false;
    }
    if (g_placeholderIcon) {
        DestroyIcon(g_placeholderIcon);
        g_placeholderIcon = nullptr;
        if (g_placeholder) { TrayDelete(PLACEHOLDER_ID); g_placeholder = false; }
    }
    for (auto& [k, e] : g_entries) { e.iconSig.clear(); ApplyEntry(e); }
    UpdatePlaceholder();
}

void SetLanguage(const std::wstring& code) {
    i18n::SetChoice(code);
    RedrawAll();  // tray tooltips and the placeholder text
    UpdateWidget();
}

void SetConnectionIcons(bool on) {
    g_connectionIcons = on;
    SaveConnectionIcons(on);
    widget::SetConnectionIcons(on);
}

void SetRingStyle(bool on) {
    g_ringStyle = on;
    SaveRingStyle(on);
    widget::SetRingStyle(on);
}

void SetShowPercentSign(bool on) {
    g_showPercentSign = on;
    SaveShowPercentSign(on);
    widget::SetShowPercentSign(on);
}

void SetStacked(bool on) {
    g_stacked = on;
    SaveStacked(on);
    widget::SetStacked(on);
}

void SetMakeRoom(bool on) {
    g_makeRoom = on;
    SaveMakeRoom(on);
    widget::SetMakeRoom(on);
}

void SetTaskbarOffset(int px) {
    SaveTaskbarOffset(px);
    if (g_useWidget) widget::Reposition();
}

void SetWidgetPlace(widget::VerticalPlace p) {
    g_verticalPlace = p;
    SaveVerticalPlace(p);
    widget::SetVerticalPlace(p);
}

void SetBeforeApps(bool on) {
    g_beforeApps = on;
    SaveBeforeApps(on);
    widget::SetBeforeApps(on);
}

void SetAfterApps(bool on) {
    g_afterApps = on;
    SaveAfterApps(on);
    widget::SetAfterApps(on);
}

void SetRingWhenCrowded(bool on) {
    g_ringWhenCrowded = on;
    SaveRingWhenCrowded(on);
    widget::SetRingWhenCrowded(on);
}

void SetHeightOffset(int px) {
    g_heightOffset = px;
    SaveHeightOffset(px);
    widget::SetHeightOffset(px);
}

void SetFarLeft(bool on) {
    g_farLeft = on;
    SaveFarLeft(on);
    widget::SetFarLeft(on);
}

void SetBrandColors(bool on) {
    g_brandColors = on;
    SaveBrandColors(on);
    RedrawAll();
    UpdateWidget();
}

void SetChargeLimit(int limit) {
    g_chargeLimit = limit;
    DWORD v = (DWORD)limit;
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"ChargeLimitAlert", REG_DWORD, &v, sizeof(v));
    for (auto& [k, e] : g_entries) e.limitWarned = false;
}

int LoadChargeLimit() {
    DWORD v = 0, sz = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"ChargeLimitAlert", RRF_RT_REG_DWORD, nullptr, &v, &sz);
    for (int l : alerts::kChargeLimits)
        if ((int)v == l) return l;
    return 0;
}

void SetTrackSince(bool on) {
    g_trackSince = on;
    SaveTrackSince(on);
    RedrawAll();
    UpdateWidget();
}

void SetTrackAwake(bool on) {
    g_trackAwake = on;
    SaveTrackAwake(on);
    RedrawAll();
    UpdateWidget();
}

void SetTrackEmpty(bool on) {
    g_trackEmpty = on;
    SaveTrackEmpty(on);
    RedrawAll();
    UpdateWidget();
}

void SetPollSeconds(DWORD seconds) {
    g_pollIntervalMs = seconds * 1000;
    SavePollSeconds(seconds);
    SetEvent(g_refreshEvt);  // poll now, so the new interval starts right away
}

void ToggleHidden(const std::wstring& key) {
    if (!g_hidden.erase(key)) g_hidden.insert(key);
    SaveHidden();
    auto it = g_entries.find(key);
    if (it != g_entries.end()) ApplyEntry(it->second);
    UpdatePlaceholder();
    UpdateWidget();
}

void RenameDevice(const std::wstring& key) {
    auto it = g_entries.find(key);
    if (it == g_entries.end()) return;
    const std::wstring originalName = it->second.st.name;
    std::wstring chosen;
    if (!PromptDeviceName(g_hwnd, DisplayName(it->second), chosen)) return;
    if (chosen == originalName) g_aliases.erase(key);
    else if (g_aliases.count(key) || g_aliases.size() < aliases::kMaxAliases) g_aliases[key] = chosen;
    else return;  // bounded registry value; don't silently drop other users' names
    SaveAliases();
    // The modal editor pumps the message queue, so polling may remove the entry.
    // Resolve the iterator again rather than dereferencing a potentially stale one.
    it = g_entries.find(key);
    if (it != g_entries.end()) ApplyEntry(it->second);
    UpdateWidget();
}

// "Choose color...": the Windows colour dialog, starting from the device's current colour; the custom
// colours row offers the brand colours.
void ChooseDeviceColor(const std::wstring& key) {
    auto it = g_entries.find(key);
    if (it == g_entries.end()) return;
    static COLORREF custom[16];
    static bool seeded = false;
    if (!seeded) {
        int count = 0;
        const BrandStyle* brands = AllBrands(count);
        for (int i = 1, n = 0; i < count && n < 16; i++, n++) custom[n] = RGB(brands[i].dark.r, brands[i].dark.g, brands[i].dark.b);
        seeded = true;
    }
    DevColor now = ColorFor(it->second.st);
    CHOOSECOLORW cc{ sizeof(cc) };
    cc.hwndOwner = g_hwnd;
    cc.lpCustColors = custom;
    cc.rgbResult = now.on ? RGB(now.dark.r, now.dark.g, now.dark.b) : RGB(255, 255, 255);
    cc.Flags = CC_RGBINIT | CC_FULLOPEN | CC_ANYCOLOR;
    if (!ChooseColorW(&cc)) return;
    if (!g_deviceColors.count(key) && g_deviceColors.size() >= aliases::kMaxAliases) return;
    wchar_t hex[8];
    swprintf(hex, 8, L"%02X%02X%02X", GetRValue(cc.rgbResult), GetGValue(cc.rgbResult), GetBValue(cc.rgbResult));
    g_deviceColors[key] = hex;
    SaveDeviceColors();
    RedrawAll();
    UpdateWidget();
}

void ResetDeviceColor(const std::wstring& key) {
    if (!g_deviceColors.erase(key)) return;
    SaveDeviceColors();
    RedrawAll();
    UpdateWidget();
}

void SetGlow(int percent) {
    g_glow = percent;
    DWORD v = (DWORD)percent;
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"GlowStrength", REG_DWORD, &v, sizeof(v));
    widget::SetGlow(percent);
    panel::Update();
}

int LoadGlow() {
    DWORD v = 100, sz = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"GlowStrength", RRF_RT_REG_DWORD, nullptr, &v, &sz);
    for (int g : kGlowSteps)
        if ((int)v == g) return g;
    return 100;
}

void ResetDeviceName(const std::wstring& key) {
    if (!g_aliases.erase(key)) return;
    SaveAliases();
    auto it = g_entries.find(key);
    if (it != g_entries.end()) ApplyEntry(it->second);
    UpdateWidget();
}

// "Forget device...": its battery history, its own name, place and alert go, and it is hidden, so an old
// device leaves the taskbar and the list of shown devices. It stays under Hidden in the panel (until it is
// no longer reported) and can be shown again from there.
void ForgetDevice(const std::wstring& key) {
    auto it = g_entries.find(key);
    const std::wstring name = it != g_entries.end() ? DisplayName(it->second) : key;
    if (ui::Message(g_hwnd, TF(L"Forget {name}? Its battery history, its own name, its place and its battery alert are removed, and it is hidden.",
                               { { L"name", name } }).c_str(),
                    T(L"Forget device"), MB_YESNO | MB_ICONQUESTION) != IDYES)
        return;
    if (!battery_history::Forget(key))
        ui::Message(g_hwnd, T(L"Could not save history changes."), T(L"Battery history"), MB_OK | MB_ICONWARNING);
    battery_intelligence::ClearChargingHistory(key);
    DeleteTrackerRecord(key);
    for (const auto& source : JoinedTo(key)) device_prefs::Get(source).joinTo.clear();
    device_prefs::Forget(key);
    g_prefsDirty = true;
    SavePrefsIfDirty();
    g_alertLatches.erase(key);
    if (g_aliases.erase(key)) SaveAliases();
    if (g_alertOverrides.erase(key)) SaveAlertThresholds();
    if (g_deviceColors.erase(key)) SaveDeviceColors();
    auto pos = std::find(g_order.begin(), g_order.end(), key);
    if (pos != g_order.end()) { g_order.erase(pos); SaveOrder(); }
    if (g_hidden.insert(key).second) SaveHidden();
    it = g_entries.find(key);
    if (it != g_entries.end()) ApplyEntry(it->second);
    UpdatePlaceholder();
    UpdateWidget();
}

void SetAlertOverride(const std::wstring& key, int threshold) {
    if (threshold == alerts::kUseDefault) g_alertOverrides.erase(key);
    else if (alerts::ValidOverride(threshold)) g_alertOverrides[key] = threshold;
    else return;
    SaveAlertThresholds();
    g_alertLatches.erase(key);
    auto it = g_entries.find(key);
    if (it != g_entries.end()) it->second.lowWarned = false;
    SetEvent(g_refreshEvt);  // reconsider with a fresh reading; never alert from stale data
}

// Swaps a shown device with its neighbour (dir -1 = left, +1 = right) and remembers the new order.
void MoveEntry(const std::wstring& key, int dir) {
    std::vector<TrayEntry*> list = OrderedEntries(true);
    auto pos = std::find_if(list.begin(), list.end(), [&](const TrayEntry* e) { return e->st.key == key; });
    if (pos == list.end()) return;
    ptrdiff_t i = pos - list.begin(), j = i + dir;
    if (j < 0 || j >= (ptrdiff_t)list.size()) return;
    std::swap(list[i], list[j]);
    std::vector<std::wstring> order;
    for (auto* e : list) order.push_back(e->st.key);
    for (auto& k : g_order)  // keep the places of devices that are not shown right now
        if (std::find(order.begin(), order.end(), k) == order.end()) order.push_back(k);
    g_order = order;
    SaveOrder();
    UpdateWidget();
}

// ---- per-device look and data, from the device's actions ------------------------------------------------

std::wstring EntryName(const std::wstring& key) {
    auto it = g_entries.find(key);
    return it != g_entries.end() ? DisplayName(it->second) : key;
}

bool Confirm(const std::wstring& text) {
    return ui::Message(g_hwnd, text.c_str(), L"KJ-BatteryHub", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
}

void PrefsChanged() {
    g_prefsDirty = true;
    SavePrefsIfDirty();
    for (auto& [k, e] : g_entries) { e.iconSig.clear(); ApplyEntry(e); }
    UpdateWidget();
}

// --trace: a free-form line in the trace log (any thread).
void TraceText(const std::wstring& text) {
    if (!g_trace) return;
    wchar_t path[MAX_PATH];
    if (!GetTempPathW(MAX_PATH, path)) return;
    wcscat_s(path, L"kj-batteryhub-trace.log");
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"a, ccs=UTF-8") != 0 || !f) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    fwprintf(f, L"%02d:%02d:%02d.%03d  %ls\n", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, text.c_str());
    fclose(f);
}

// "Disconnect idle Bluetooth controllers" (opt-in, off by default; see controller_idle.h).
int g_idleMinutes = 0;                            // 0 = off, else one of controller_idle::kIntervals
controller_idle::Disconnector* g_idle = nullptr;  // owned by g_sources
struct IdleNotice { std::wstring key, name; int minutes; };

int LoadIdleMinutes() {
    DWORD v = 0, sz = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"IdleControllerDisconnectMinutes", RRF_RT_REG_DWORD, nullptr, &v, &sz);
    return controller_idle::ValidInterval(v);
}

bool NoIdleDisconnect(const std::wstring& key) {
    const device_prefs::Prefs* p = device_prefs::Find(key);
    return p && p->extra.count(L"noidle");
}

// Hands the listed Bluetooth game controllers to the watcher (nothing while the option is off).
void UpdateIdleTargets() {
    if (!g_idle) return;
    std::vector<controller_idle::Target> targets;
    if (g_idleMinutes)
        for (const auto& [k, e] : g_entries)
            if (e.st.connected && e.st.kind == DeviceKind::Gamepad && !e.st.btContainer.empty())
                targets.push_back({ k, DisplayName(e), e.st.btContainer, NoIdleDisconnect(k) });
    g_idle->Configure(g_idleMinutes, std::move(targets));
}

void SetIdleMinutes(int minutes) {
    g_idleMinutes = controller_idle::ValidInterval((std::uint32_t)minutes);
    DWORD v = (DWORD)g_idleMinutes;
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"IdleControllerDisconnectMinutes", REG_DWORD, &v, sizeof(v));
    UpdateIdleTargets();
}

void ToggleNoIdleDisconnect(const std::wstring& key) {
    auto& extra = device_prefs::Get(key).extra;
    if (extra.count(L"noidle")) extra.erase(L"noidle");
    else extra[L"noidle"] = L"1";
    PrefsChanged();
    UpdateIdleTargets();
}

void ChooseDeviceIcon(const std::wstring& key) {
    wchar_t file[MAX_PATH] = {};
    std::wstring filter = std::wstring(T(L"Images")) + L" (*.ico;*.png;*.bmp;*.gif;*.jpg;*.jpeg)";
    filter.push_back(L'\0');
    filter += L"*.ico;*.png;*.bmp;*.gif;*.jpg;*.jpeg";
    filter.push_back(L'\0');
    filter.push_back(L'\0');
    std::wstring title = T(L"Custom icon...");
    OPENFILENAMEW ofn{ sizeof(ofn) };
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = filter.c_str();
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = title.c_str();
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return;
    if (!icon_image::Readable(file)) {
        ui::Message(g_hwnd, T(L"This picture cannot be read. Choose an ICO, PNG, BMP, GIF or JPEG file."), L"KJ-BatteryHub", MB_OK | MB_ICONWARNING);
        return;
    }
    icon_image::ClearCache();
    device_prefs::Get(key).icon = file;
    PrefsChanged();
}

void SetBatteryOnly(const std::wstring& key, bool on) {
    if (on) {
        std::wstring q = TF(L"Only the level of {name} will be shown: nothing is recorded or worked out for it, and its battery history and statistics are deleted now. Continue?",
                            { { L"name", EntryName(key) } });
        if (!Confirm(q)) return;
        ClearMeasurements(key);
    }
    device_prefs::Get(key).batteryOnly = on;
    PrefsChanged();
}

void ResetMeasurements(const std::wstring& key) {
    std::wstring q = TF(L"Delete the battery history and statistics of {name}? Measuring starts again from now.", { { L"name", EntryName(key) } });
    if (!Confirm(q)) return;
    ClearMeasurements(key);
    UpdateWidget();
}

// Shows `key` (and the connections joined to it) under `target` from now on.
void JoinDevices(const std::wstring& key, const std::wstring& target) {
    std::wstring into = JoinTarget(target);
    if (into == key) return;
    for (const auto& source : JoinedTo(key)) device_prefs::Get(source).joinTo = into;
    device_prefs::Get(key).joinTo = into;
    g_prefsDirty = true;
    SavePrefsIfDirty();
    auto it = g_entries.find(key);
    if (it != g_entries.end()) {
        if (it->second.added) TrayDelete(it->second.uid);
        if (it->second.icon) DestroyIcon(it->second.icon);
        g_entries.erase(it);
    }
    UpdateWidget();
    SetEvent(g_refreshEvt);  // read both connections now, under the one device
}

void SeparateDevices(const std::wstring& key) {
    for (const auto& source : JoinedTo(key)) device_prefs::Get(source).joinTo.clear();
    g_prefsDirty = true;
    SavePrefsIfDirty();
    SetEvent(g_refreshEvt);
}

// ---- opt-in headset settings (HeadsetControl) ------------------------------------------------
// The one exception to the read-only rule: with "Headset controls (HeadsetControl)" on, a headset's actions offer
// the settings HeadsetControl lists for it, and headsetcontrol.exe runs only when one is clicked. Nothing is
// sent on a poll, at startup, on a timer or after a reconnect. Headsets don't report most of these values back,
// so the tick shows the last value set from here (saved per device key), not a reading.

// The HeadsetControl headset behind a device: its own "hsc:VID:PID" entry, or a headset read by a built-in
// driver whose vendor id matches exactly one headset in HeadsetControl's list.
const hsc::Info* HeadsetControlFor(const TrayEntry& e, const std::vector<hsc::Info>& devices) {
    const std::wstring& k = e.st.key;
    if (k.rfind(L"hsc:", 0) == 0 && k.size() >= 13) {
        USHORT vid = (USHORT)wcstoul(k.substr(4, 4).c_str(), nullptr, 16), pid = (USHORT)wcstoul(k.substr(9, 4).c_str(), nullptr, 16);
        for (const auto& d : devices)
            if (d.vid == vid && d.pid == pid) return &d;
        return nullptr;
    }
    if (e.st.kind != DeviceKind::Headset || !e.st.vid) return nullptr;
    const hsc::Info* match = nullptr;
    for (const auto& d : devices)
        if (d.vid == e.st.vid) {
            if (match) return nullptr;  // two headsets of that brand: can't tell which one this is
            match = &d;
        }
    return match;
}

const wchar_t* HeadsetSettingName(headset_settings::Setting s) {
    using headset_settings::Setting;
    switch (s) {
        case Setting::Lights: return T(L"Lights");
        case Setting::Sidetone: return T(L"Sidetone");
        case Setting::InactiveTime: return T(L"Auto power-off");
        case Setting::VoicePrompts: return T(L"Voice prompts");
        case Setting::EqPreset: return T(L"Equalizer preset");
    }
    return L"";
}

std::wstring HeadsetChoiceLabel(headset_settings::Setting s, int value, const hsc::Info& info) {
    using headset_settings::Setting;
    switch (s) {
        case Setting::Lights:
        case Setting::VoicePrompts: return T(value ? L"On" : L"Off");
        case Setting::Sidetone: return T(value == 0 ? L"Off" : value == 32 ? L"Low" : value == 64 ? L"Medium" : L"High");
        case Setting::InactiveTime: return value == 0 ? T(L"Never") : TF(L"{minutes} min", { { L"minutes", std::to_wstring(value) } });
        case Setting::EqPreset:
            if (value >= 0 && value < (int)info.eqPresets.size() && !info.eqPresets[value].empty()) return info.eqPresets[value];
            return TF(L"Preset {number}", { { L"number", std::to_wstring(value + 1) } });
    }
    return L"";
}

// A click on a headset setting: the slot is checked against the headset's capabilities again before anything runs.
void ApplyHeadsetSetting(const std::wstring& key, const hsc::Info& info, int slot) {
    headset_settings::Setting setting;
    int value = 0;
    std::vector<std::wstring> argv;
    int eqCount = (int)info.eqPresets.size();
    if (!g_headsetControls || !headset_settings::DecodeSlot(slot, info.caps, eqCount, setting, value) ||
        !headset_settings::BuildArgs(info.caps, eqCount, info.vid, info.pid, setting, value, argv))
        return;
    if (!hsc::ApplyAsync(g_hwnd, WM_HSC_RESULT, key, headset_settings::Find(setting)->pref, value, argv))
        ShowAppNotice(T(L"Headset settings"), T(L"HeadsetControl was not found."));
}

void OnHeadsetSettingResult(hsc::ApplyResult* r) {
    TraceText(L"headsetcontrol: " + r->command + L"  -> " + (r->ok ? L"ok" : L"failed") + (r->output.empty() ? L"" : L": " + r->output));
    auto it = g_entries.find(r->key);
    std::wstring name = it != g_entries.end() ? DisplayName(it->second) : L"Headset";
    std::wstring setting;
    for (const auto& i : headset_settings::Settings())
        if (r->pref == i.pref) setting = HeadsetSettingName(i.setting);
    if (r->ok) {
        device_prefs::Get(r->key).extra[r->pref] = std::to_wstring(r->value);
        PrefsChanged();
        ShowAppNotice(T(L"Headset settings"), TF(L"{setting} changed on {name}.", { { L"setting", setting }, { L"name", name } }));
    } else {
        ShowAppNotice(T(L"Headset settings"), TF(L"Could not change {setting} on {name}: {error}",
                                                 { { L"setting", setting }, { L"name", name }, { L"error", r->output } }));
    }
    delete r;
}

void OpenDashboard(const std::wstring& key = L"") {
    panel::Hide();
    dashboard::Show(g_hwnd);
    std::vector<DeviceStatus> live;
    for (auto& [k, e] : g_entries) live.push_back(e.st);
    dashboard::UpdateDevices(live, battery_history::GetStore());
    if (!key.empty()) dashboard::SelectDevice(key);
}

// The history viewer's device buttons follow the app's device order and names.
std::wstring g_lastHistoryKey;
void SyncHistoryDevices() {
    std::vector<std::pair<std::wstring, std::wstring>> list;
    for (TrayEntry* e : OrderedEntries(false)) list.push_back({ e->st.key, DisplayName(*e) });
    battery_history::SetDevices(list);
}
// The panel's History tab on that device.
void OpenHistory(const std::wstring& key) {
    if (!g_entries.count(key)) return;
    g_lastHistoryKey = key;
    panel::Show(panel::Tab::History, key);
}
// The larger history window (custom period, bigger chart), from the panel.
void OpenHistoryWindow(const std::wstring& key, bool custom) {
    auto it = g_entries.find(key);
    if (it == g_entries.end()) return;
    SyncHistoryDevices();
    g_lastHistoryKey = key;
    panel::Hide();
    battery_history::Show(g_hwnd, key, DisplayName(it->second), custom);
}
// "Battery history..." in the main menu: the device viewed last, else the first one shown.
void OpenHistory() {
    if (g_entries.count(g_lastHistoryKey)) { OpenHistory(g_lastHistoryKey); return; }
    auto list = OrderedEntries(true);
    if (list.empty()) list = OrderedEntries(false);
    if (!list.empty()) OpenHistory(list.front()->st.key);
}

// Every command of the panel (the ids of the former tray menu). The numbered ones (languages, monitors,
// devices) use the same lists the panel was built from.
void RunCommand(UINT cmd) {
    switch (cmd) {
        case ID_REFRESH: SetEvent(g_refreshEvt); break;
        case ID_AUTOSTART: SetAutostart(!AutostartEnabled()); break;
        case ID_HIDE_LAST_KNOWN: SetHideLastKnown(!g_hideLastKnown); break;
        case ID_KEEP_MOUSE_LAST_KNOWN: SetKeepMouseLastKnown(!g_keepMouseLastKnown); break;
        case ID_TRAY_WHEN_EMPTY: SetTrayWhenEmpty(!g_trayWhenEmpty); break;
        case ID_SHOW_DISCONNECTED: SetShowDisconnectedDevices(!g_showDisconnectedDevices); break;
        case ID_DIM_SLEEPING: SetDimSleeping(!g_dimSleeping); break;
        case ID_RECORD_HISTORY: g_recordHistory = !g_recordHistory; SaveRecordHistory(g_recordHistory); UpdateWidget(); break;
        case ID_OPEN_HISTORY: OpenHistory(); break;
        case ID_CLICK_HISTORY: g_clickHistory = !g_clickHistory; SaveBoolSetting(L"ClickOpensHistory", g_clickHistory); break;
        case ID_LIMIT_OFF: SetChargeLimit(0); break;
        case ID_SHORT_RUNTIME_ALERT: g_shortRuntimeAlert = !g_shortRuntimeAlert; SaveBoolSetting(L"ShortRuntimeAlert", g_shortRuntimeAlert); break;
        case ID_CHART_DAYS_FIRST:
        case ID_CHART_DAYS_FIRST + 1:
        case ID_CHART_DAYS_FIRST + 2:
        case ID_CHART_DAYS_FIRST + 3:
            g_cardChartDays = kChartDays[cmd - ID_CHART_DAYS_FIRST];
            SaveCardChartDays(g_cardChartDays);
            widget::SetCardChartDays(g_cardChartDays);
            UpdateWidget();
            break;
        case ID_KEEP_DAYS_FIRST:
        case ID_KEEP_DAYS_FIRST + 1:
        case ID_KEEP_DAYS_FIRST + 2:
        case ID_KEEP_DAYS_FIRST + 3: {
            const int days = kKeepDays[cmd - ID_KEEP_DAYS_FIRST];
            if (days == g_keepDays) break;
            // A shorter period deletes readings at once: ask first when there are any to delete.
            if (const size_t n = battery_history::ExpiredWith(days)) {
                const std::wstring msg = TF(L"This deletes {count} readings older than the new period. They can't be restored.",
                                            { { L"count", std::to_wstring(n) } });
                if (ui::Message(g_hwnd, msg.c_str(), kAppName, MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2) != IDOK) {
                    panel::Update();
                    break;
                }
            }
            g_keepDays = days;
            SaveKeepDays(days);
            battery_history::SetKeepDays(days);
            UpdateWidget();
            panel::Update();
            break;
        }
        case ID_HOVER_CARD:
        case ID_HOVER_CHART:
            if (cmd == ID_HOVER_CARD) { g_hoverCard = !g_hoverCard; SaveBoolSetting(L"HoverCard", g_hoverCard); }
            else { g_hoverChart = !g_hoverChart; SaveBoolSetting(L"HoverCardChart", g_hoverChart); }
            widget::SetCardOptions(g_hoverCard, g_hoverChart);
            UpdateWidget();
            break;
        case ID_TRACK_SINCE: SetTrackSince(!g_trackSince); break;
        case ID_TRACK_AWAKE: SetTrackAwake(!g_trackAwake); break;
        case ID_TRACK_EMPTY: SetTrackEmpty(!g_trackEmpty); break;
        case ID_CHARGED_ALERT: g_chargedAlert = !g_chargedAlert; SaveBoolSetting(L"ChargedAlert", g_chargedAlert); break;
        case ID_TIERED_ALERTS: g_tieredAlerts = !g_tieredAlerts; SaveBoolSetting(L"TieredAlerts", g_tieredAlerts); break;
        case ID_DASHBOARD: OpenDashboard(); break;
        case ID_HEADSET_CONTROLS: g_headsetControls = !g_headsetControls; SaveBoolSetting(L"HeadsetControls", g_headsetControls); break;
        case ID_AUTO_DETECT:
            g_autoDetect = !g_autoDetect;
            SetAutoDetectEnabled(g_autoDetect);
            SaveBoolSetting(L"AutoDetect", g_autoDetect);
            RefreshSoon(0);
            break;
        case ID_DISPLAYFUSION:
            g_displayFusionBars = !g_displayFusionBars;
            SaveBoolSetting(L"DisplayFusionTaskbars", g_displayFusionBars);
            widget::SetDisplayFusionTaskbars(g_displayFusionBars);
            break;
        case ID_REPORT_BUG: {
            std::vector<DeviceStatus> devices;
            for (auto& [k, e] : g_entries) devices.push_back(e.st);
            report::ShowBug(g_inst, g_hwnd, std::move(devices), g_unsupported);
            break;
        }
        case ID_ANIMATE_CHARGING:
            g_animateCharging = !g_animateCharging;
            SaveBoolSetting(L"AnimateCharging", g_animateCharging);
            widget::SetAnimateCharging(g_animateCharging);
            break;
        case ID_TRAY_DEVICE_ICONS:
            g_trayDeviceIcons = !g_trayDeviceIcons;
            SaveBoolSetting(L"TrayDeviceIcons", g_trayDeviceIcons);
            for (auto& [k, e] : g_entries) ApplyEntry(e);
            break;
        case ID_RUNTIME_WIDGET: g_runtimeWidget = !g_runtimeWidget; SaveRuntimeWidget(g_runtimeWidget); UpdateWidget(); break;
        case ID_WIDGET_BACKGROUND: SetWidgetBackground(!g_widgetBackground); break;
        case ID_MONITOR_ALL: SetWidgetMonitor(L"all"); break;
        case ID_LANG_AUTO: SetLanguage(L""); break;
        case ID_LANG_ADD: i18n::OpenUserFolder(); break;
        case ID_MONITOR_MAIN: SetWidgetMonitor(L"main"); break;
        case ID_BRAND_COLORS: SetBrandColors(!g_brandColors); break;
        case ID_FOLLOW_WINDHAWK:
            g_followWindhawk = !g_followWindhawk;
            SaveBoolSetting(L"FollowWindhawk", g_followWindhawk);
            widget::SetFollowXamlTray(g_followWindhawk && g_windhawk);
            break;
        case ID_STACKED: SetStacked(!g_stacked); break;
        case ID_PERCENT_SIGN: SetShowPercentSign(!g_showPercentSign); break;
        case ID_RING_STYLE: SetRingStyle(!g_ringStyle); break;
        case ID_CONNECTION_ICONS: SetConnectionIcons(!g_connectionIcons); break;
        case ID_MAKE_ROOM: SetMakeRoom(!g_makeRoom); break;
        case ID_PLACE_AUTO: SetWidgetPlace(widget::VerticalPlace::Auto); break;
        case ID_PLACE_TOP: SetWidgetPlace(widget::VerticalPlace::Top); break;
        case ID_PLACE_TRAY: SetWidgetPlace(widget::VerticalPlace::AboveTray); break;
        case ID_PLACE_BOTTOM: SetWidgetPlace(widget::VerticalPlace::Bottom); break;
        case ID_FAR_LEFT:  // the left spots exclude each other
            if (!g_farLeft && g_beforeApps) SetBeforeApps(false);
            if (!g_farLeft && g_afterApps) SetAfterApps(false);
            SetFarLeft(!g_farLeft);
            break;
        case ID_BEFORE_APPS:
            if (!g_beforeApps && g_farLeft) SetFarLeft(false);
            if (!g_beforeApps && g_afterApps) SetAfterApps(false);
            SetBeforeApps(!g_beforeApps);
            break;
        case ID_AFTER_APPS:
            if (!g_afterApps && g_farLeft) SetFarLeft(false);
            if (!g_afterApps && g_beforeApps) SetBeforeApps(false);
            SetAfterApps(!g_afterApps);
            break;
        case ID_RING_CROWDED: SetRingWhenCrowded(!g_ringWhenCrowded); break;
        case ID_MODE_WIDGET:
        case ID_MODE_MYFINDER:
            if (g_myFinder != (cmd == ID_MODE_MYFINDER)) {
                g_myFinder = cmd == ID_MODE_MYFINDER;
                SaveBoolSetting(L"MyFinderWidget", g_myFinder);
                widget::SetMyFinder(g_myFinder);
                g_useWidget = false;  // the host changed: Reconcile re-creates the strip and refreshes it
            }
            SetMode(true);
            break;
        case ID_MODE_TRAY: SetMode(false); break;
        case ID_REPORT: report::Show(g_inst, g_hwnd); break;
        case ID_FORK_PAGE: ShellExecuteW(nullptr, L"open", L"https://github.com/Kjerne/KJ-BatteryHub", nullptr, nullptr, SW_SHOWNORMAL); break;
        case ID_UPDATE: updates::Activate(g_hwnd); break;
        case ID_AUTO_UPDATE: updates::ToggleAutomatic(); break;
        case ID_EXIT: DestroyWindow(g_hwnd); break;
        default: {
            if (cmd >= ID_POSITION_FIRST && cmd < ID_POSITION_FIRST + ARRAYSIZE(POSITION_OFFSETS)) {
                SetTaskbarOffset(POSITION_OFFSETS[cmd - ID_POSITION_FIRST]);
                break;
            }
            if (cmd == ID_POSITION_FIRST + ARRAYSIZE(POSITION_OFFSETS)) {
                int px = 0;
                if (PromptTaskbarOffset(g_hwnd, LoadTaskbarOffset(), px)) SetTaskbarOffset(px);
                break;
            }
            if (cmd >= ID_LIMIT_FIRST && cmd < ID_LIMIT_FIRST + (UINT)alerts::kChargeLimitCount) {
                SetChargeLimit(alerts::kChargeLimits[cmd - ID_LIMIT_FIRST]);
                break;
            }
            if (cmd >= ID_HEIGHT_FIRST && cmd < ID_HEIGHT_FIRST + ARRAYSIZE(HEIGHT_OFFSETS)) {
                SetHeightOffset(HEIGHT_OFFSETS[cmd - ID_HEIGHT_FIRST]);
                break;
            }
            if (cmd == ID_IDLE_OFF) { SetIdleMinutes(0); break; }
            if (cmd >= ID_IDLE_FIRST && cmd < ID_IDLE_FIRST + ARRAYSIZE(controller_idle::kIntervals)) {
                SetIdleMinutes(controller_idle::kIntervals[cmd - ID_IDLE_FIRST]);
                break;
            }
            if (cmd >= ID_HSC_FIRST && cmd < ID_HSC_FIRST + HSC_MAX_DEVICES * headset_settings::kSlotCount) {
                std::vector<TrayEntry*> all = OrderedEntries(false);
                size_t index = (cmd - ID_HSC_FIRST) / headset_settings::kSlotCount;
                if (g_headsetControls && index < all.size()) {
                    const std::vector<hsc::Info> hscDevices = hsc::Devices();
                    if (const hsc::Info* info = HeadsetControlFor(*all[index], hscDevices))
                        ApplyHeadsetSetting(all[index]->st.key, *info, (int)((cmd - ID_HSC_FIRST) % headset_settings::kSlotCount));
                }
                break;
            }
            if (cmd >= ID_GLOW_FIRST && cmd < ID_GLOW_FIRST + ARRAYSIZE(kGlowSteps)) {
                SetGlow(kGlowSteps[cmd - ID_GLOW_FIRST]);
                break;
            }
            if (cmd >= ID_POLL_FIRST && cmd < ID_POLL_FIRST + ARRAYSIZE(POLL_SECONDS)) {
                SetPollSeconds(POLL_SECONDS[cmd - ID_POLL_FIRST]);
                break;
            }
            if (cmd >= ID_LANG_FIRST && cmd < ID_LANG_FIRST + 64) {
                auto languages = i18n::Available();
                if (cmd - ID_LANG_FIRST < languages.size()) SetLanguage(languages[cmd - ID_LANG_FIRST].code);
                break;
            }
            if (cmd >= ID_MONITOR_FIRST && cmd < ID_MONITOR_FIRST + 31) {
                auto monitors = widget::OtherMonitors();
                if (cmd - ID_MONITOR_FIRST < monitors.size()) SetWidgetMonitor(monitors[cmd - ID_MONITOR_FIRST].id);
                break;
            }
            std::vector<TrayEntry*> all = OrderedEntries(false);
            if (cmd >= ID_DEVICE_FIRST && cmd < ID_DEVICE_FIRST + all.size() * DEV_STRIDE) {
                std::wstring key = all[(cmd - ID_DEVICE_FIRST) / DEV_STRIDE]->st.key;
                switch ((cmd - ID_DEVICE_FIRST) % DEV_STRIDE) {
                    case DEV_TOGGLE: ToggleHidden(key); break;
                    case DEV_LEFT:   MoveEntry(key, -1); break;
                    case DEV_RIGHT:  MoveEntry(key, +1); break;
                    case DEV_RENAME: RenameDevice(key); break;
                    case DEV_RESET_NAME: ResetDeviceName(key); break;
                    case DEV_ALERT_DEFAULT: SetAlertOverride(key, alerts::kUseDefault); break;
                    case DEV_ALERT_OFF: SetAlertOverride(key, alerts::kDisabled); break;
                    case DEV_HISTORY: OpenHistory(key); break;
                    case DEV_FORGET: ForgetDevice(key); break;
                    case DEV_COLOR: ChooseDeviceColor(key); break;
                    case DEV_COLOR_RESET: ResetDeviceColor(key); break;
                    case DEV_DASHBOARD: OpenDashboard(key); break;
                    case DEV_BATTERY_ONLY: SetBatteryOnly(key, !device_prefs::BatteryOnly(key)); break;
                    case DEV_RESET_MEASUREMENTS: ResetMeasurements(key); break;
                    case DEV_ICON_FILE: ChooseDeviceIcon(key); break;
                    case DEV_ICON_BUILTIN: device_prefs::Get(key).icon.clear(); PrefsChanged(); break;
                    case DEV_SEPARATE: SeparateDevices(key); break;
                    case DEV_NO_IDLE: ToggleNoIdleDisconnect(key); break;
                    default: {
                        UINT slot = (cmd - ID_DEVICE_FIRST) % DEV_STRIDE;
                        if (slot >= DEV_ALERT_FIRST && slot < DEV_ALERT_FIRST + alerts::kThresholdCount) {
                            SetAlertOverride(key, alerts::kThresholds[slot - DEV_ALERT_FIRST]);
                        } else if (slot >= DEV_WARN_FIRST && slot < DEV_WARN_FIRST + ARRAYSIZE(kWarnLevels)) {
                            int w = kWarnLevels[slot - DEV_WARN_FIRST];
                            device_prefs::Get(key).warn = w == 15 ? 0 : w;
                            PrefsChanged();
                        } else if (slot >= DEV_JOIN_FIRST) {
                            std::vector<TrayEntry*> others;
                            for (TrayEntry* o : all)
                                if (o->st.key != key) others.push_back(o);
                            if (slot - DEV_JOIN_FIRST < others.size()) JoinDevices(key, others[slot - DEV_JOIN_FIRST]->st.key);
                        }
                        break;
                    }
                }
            }
        }
    }
    panel::Update();
}

// ---- the panel's data --------------------------------------------------------------------------

std::vector<panel::Device> PanelDevices() {
    std::vector<panel::Device> out;
    for (TrayEntry* e : OrderedEntries(false)) {
        const auto& s = e->st;
        panel::Device d;
        d.key = s.key;
        d.name = DisplayName(*e);
        d.connection = s.via.empty() ? std::wstring() : ConnectionText(s.via);
        d.connected = s.connected;
        d.hidden = IsHidden(s.key);
        d.glyph = widget::DeviceGlyph(s.kind, s.via == L"Bluetooth");
        if (DevColor c = ColorFor(s); c.on) {
            d.color = RGB(c.dark.r, c.dark.g, c.dark.b);  // the panel is dark
            d.glow = g_glow;
        }
        const bool lastKnown = s.connected && s.percent < 0 && e->lastPct >= 0;
        d.percent = !s.connected ? -1 : s.percent >= 0 ? s.percent : e->lastPct;
        d.dim = ShouldDim(s) || IsStale(*e) || lastKnown;
        d.charging = s.connected && !s.asleep && s.charging && !s.full && d.percent < 100;
        d.low = s.connected && d.percent >= 0 && d.percent <= LOW_BATTERY && !d.charging;
        if (!s.levelText.empty() && s.percent >= 0) d.level = T(s.levelText);
        else if (d.percent >= 0) d.level = std::to_wstring(d.percent) + L"%";
        else d.level = L"\u2013";
        std::vector<std::wstring> parts;
        if (!s.connected) parts.push_back(T(L"off / not connected"));
        if (lastKnown) parts.push_back(T(L"last known"));
        if (!s.detail.empty() && s.percent >= 0) parts.push_back(s.detail);
        if (s.full || (s.charging && s.percent >= 100)) {
            parts.push_back(T(L"fully charged"));
        } else if (int mins = s.charging ? charge::MinutesToFull(e->charge, (int64_t)time(nullptr)) : -1; mins > 0) {
            parts.push_back(std::wstring(T(L"charging")) + L", " + TF(L"full in {time}", { { L"time", ApproxMinutes(mins) } }));
        } else if (s.charging) {
            parts.push_back(T(L"charging"));
        }
        if (s.asleep) parts.push_back(T(L"asleep"));
        if (!s.note.empty() && s.percent < 0) parts.push_back(T(s.note));
        if (d.hidden) parts.push_back(g_wantWidget ? T(L"not on the taskbar") : T(L"not in the tray"));
        for (size_t i = 0; i < parts.size(); ++i) d.status += (i ? L", " : L"") + parts[i];
        for (const auto& line : TrackingLines(*e)) d.details += (d.details.empty() ? L"" : L"  ·  ") + line;
        if (g_recordHistory && s.connected && !s.charging && !s.full) d.timeToEmpty = battery_history::TimeToEmpty(s.key);
        out.push_back(std::move(d));
    }
    return out;
}

// A device's actions in the panel (right-click on it): show / hide, move, rename, its low battery alert,
// history. Commands are ID_DEVICE_FIRST + index * DEV_STRIDE + DeviceCmd, index in OrderedEntries(false).
std::vector<panel::Choice> PanelDeviceActions(const std::wstring& key) {
    std::vector<panel::Choice> out;
    std::vector<TrayEntry*> all = OrderedEntries(false), shown = OrderedEntries(true);
    auto it = std::find_if(all.begin(), all.end(), [&](TrayEntry* e) { return e->st.key == key; });
    if (it == all.end()) return out;
    const UINT base = ID_DEVICE_FIRST + (UINT)(it - all.begin()) * DEV_STRIDE;
    auto pos = std::find(shown.begin(), shown.end(), *it);
    const bool canLeft = pos != shown.end() && pos != shown.begin();
    const bool canRight = pos != shown.end() && pos + 1 != shown.end();
    out.push_back({ g_wantWidget ? T(L"Show on the taskbar") : T(L"Show in the tray"), base + DEV_TOGGLE, !IsHidden(key) });
    out.push_back({ g_wantWidget ? T(L"Move left") : T(L"Move up"), base + DEV_LEFT, false, canLeft });
    out.push_back({ g_wantWidget ? T(L"Move right") : T(L"Move down"), base + DEV_RIGHT, false, canRight });
    out.push_back({ T(L"Rename device..."), base + DEV_RENAME });
    out.push_back({ T(L"Reset to original name"), base + DEV_RESET_NAME, false, g_aliases.count(key) != 0 });
    out.push_back({ T(L"Choose color..."), base + DEV_COLOR });
    out.push_back({ T(L"Reset color"), base + DEV_COLOR_RESET, false, g_deviceColors.count(key) != 0 });
    const int threshold = alerts::OverrideFor(g_alertOverrides, key);
    auto alert = [](const std::wstring& v) { return TF(L"Battery alert: {value}", { { L"value", v } }); };
    out.push_back({ alert(T(L"Use default (15%)")), base + DEV_ALERT_DEFAULT, threshold == alerts::kUseDefault });
    out.push_back({ alert(T(L"Disable notifications")), base + DEV_ALERT_OFF, threshold == alerts::kDisabled });
    for (int i = 0; i < alerts::kThresholdCount; ++i)
        out.push_back({ alert(std::to_wstring(alerts::kThresholds[i]) + L"%"), base + DEV_ALERT_FIRST + (UINT)i,
                        threshold == alerts::kThresholds[i] });
    {
        const int level = device_prefs::WarnLevel(key);
        for (UINT w = 0; w < ARRAYSIZE(kWarnLevels); w++)
            out.push_back({ TF(L"Red at or below: {value}", { { L"value", std::to_wstring(kWarnLevels[w]) + L"%" } }),
                            base + DEV_WARN_FIRST + w, level == kWarnLevels[w] });
    }
    const device_prefs::Prefs* prefs = device_prefs::Find(key);
    out.push_back({ T(L"Custom icon..."), base + DEV_ICON_FILE });
    out.push_back({ T(L"Use the built-in icon"), base + DEV_ICON_BUILTIN, false, prefs && !prefs->icon.empty() });
    out.push_back({ T(L"View in dashboard..."), base + DEV_DASHBOARD });
    if (g_headsetControls) {  // HeadsetControl's last battery poll; nothing is run to build the list
        const size_t index = (size_t)(it - all.begin());
        const std::vector<hsc::Info> hscDevices = hsc::Devices();
        if (const hsc::Info* info = index < HSC_MAX_DEVICES ? HeadsetControlFor(**it, hscDevices) : nullptr) {
            const UINT first = ID_HSC_FIRST + (UINT)index * headset_settings::kSlotCount;
            const int eqCount = (int)info->eqPresets.size();
            for (const auto& i : headset_settings::Settings()) {
                int n = headset_settings::ChoiceCount(i, info->caps, eqCount);
                int last = INT_MIN;  // last value set from here (headsets don't report most of these back)
                if (prefs) {
                    auto v = prefs->extra.find(i.pref);
                    if (v != prefs->extra.end()) last = _wtoi(v->second.c_str());
                }
                for (int c = 0; c < n; c++) {
                    int v = headset_settings::ChoiceValue(i, c);
                    out.push_back({ std::wstring(HeadsetSettingName(i.setting)) + L": " + HeadsetChoiceLabel(i.setting, v, *info),
                                    first + i.firstSlot + c, v == last });
                }
            }
        }
    }
    {   // two connections of one device
        UINT n = 0;
        for (TrayEntry* other : all) {
            if (other == *it) continue;
            if (n >= 64) break;
            std::wstring label = DisplayName(*other);
            if (!other->st.via.empty()) label += L"  \u00B7  " + ConnectionText(other->st.via);
            out.push_back({ TF(L"Join with {device}", { { L"device", label } }), base + DEV_JOIN_FIRST + n++ });
        }
        if (!JoinedTo(key).empty()) out.push_back({ T(L"Separate the connections again"), base + DEV_SEPARATE });
    }
    if ((*it)->st.kind == DeviceKind::Gamepad && !(*it)->st.btContainer.empty())
        out.push_back({ T(L"Never disconnect this controller when idle"), base + DEV_NO_IDLE, NoIdleDisconnect(key), g_idleMinutes != 0 });
    out.push_back({ T(L"Battery only (no history, statistics or forecast)"), base + DEV_BATTERY_ONLY, prefs && prefs->batteryOnly });
    out.push_back({ T(L"Reset measurements..."), base + DEV_RESET_MEASUREMENTS });
    out.push_back({ T(L"Forget device..."), base + DEV_FORGET });
    return out;
}

std::wstring PanelFooter() {
    return g_updatedAt.empty() ? std::wstring(T(L"Reading batteries...")) : TF(L"Updated {time}", { { L"time", g_updatedAt } });
}

std::vector<panel::Setting> PanelSettings() {
    using K = panel::Setting::Kind;
    std::vector<panel::Setting> out;
    auto page = [&](const wchar_t* label) { out.push_back({ K::Page, T(label) }); };
    auto section = [&](const std::wstring& label) { out.push_back({ K::Section, label }); };
    auto hint = [&](const std::wstring& label) { out.push_back({ K::Hint, label }); };
    auto toggle = [&](const std::wstring& label, UINT cmd, bool on, bool enabled = true) {
        panel::Setting s{ K::Toggle, label, cmd, on, enabled };
        out.push_back(s);
    };
    auto button = [&](const std::wstring& label, UINT cmd, bool enabled = true) {
        panel::Setting s{ K::Button, label, cmd, false, enabled };
        out.push_back(s);
    };
    auto select = [&](const std::wstring& label, std::vector<panel::Choice> choices, bool enabled = true) {
        panel::Setting s{ K::Select, label, 0, false, enabled };
        s.choices = std::move(choices);
        out.push_back(s);
    };

    // General
    page(L"General");
    {
        std::vector<panel::Choice> c{ { T(L"Automatic (Windows language)"), ID_LANG_AUTO, i18n::Choice().empty() } };
        auto languages = i18n::Available();
        if (languages.size() > 64) languages.resize(64);
        for (UINT i = 0; i < languages.size(); i++)
            c.push_back({ languages[i].name, ID_LANG_FIRST + i,
                          !i18n::Choice().empty() && _wcsicmp(languages[i].code.c_str(), i18n::Choice().c_str()) == 0 });
        select(T(L"Language"), c);
    }
    {
        std::vector<panel::Choice> c;
        for (UINT i = 0; i < ARRAYSIZE(POLL_SECONDS); i++) {
            DWORD s = POLL_SECONDS[i];
            c.push_back({ s < 60 ? TF(L"{seconds} s", { { L"seconds", std::to_wstring(s) } })
                                 : TF(L"{minutes} min", { { L"minutes", std::to_wstring(s / 60) } }),
                          ID_POLL_FIRST + i, s * 1000 == g_pollIntervalMs });
        }
        select(T(L"Check battery every"), c);
    }
    toggle(T(L"Start with Windows"), ID_AUTOSTART, AutostartEnabled());
    section(T(L"Updates"));
    toggle(T(L"Automatically check for updates"), ID_AUTO_UPDATE, updates::AutomaticEnabled(), updates::Supported());
    button(updates::MenuLabel(), ID_UPDATE, !updates::Busy());
    section(T(L"More"));
    button(T(L"Add your own language..."), ID_LANG_ADD);
    button(T(L"Request support for a device..."), ID_REPORT);
    button(T(L"Report a bug..."), ID_REPORT_BUG);
    section(T(L"About"));
    hint(TF(L"KJ-BatteryHub {version}, a fork of BatteryHub by krisgfx9 with longer battery history and this panel. Free software under the GNU GPL v3.",
            { { L"version", WB_VERSION_WSTRING } }));
    button(T(L"KJ-BatteryHub on GitHub"), ID_FORK_PAGE);
    button(T(L"Exit KJ-BatteryHub"), ID_EXIT);

    // Taskbar (the menu's Display settings)
    page(L"Taskbar");
    {
        std::vector<panel::Choice> c{ { T(L"Show on the taskbar (icon + percentage)"), ID_MODE_WIDGET, g_wantWidget && !g_myFinder },
                                      { T(L"Show as tray icons"), ID_MODE_TRAY, !g_wantWidget } };
        if (g_myFinder || FindWindowW(L"MyFinderApp", nullptr))
            c.push_back({ T(L"Show on MyDockFinder (experimental)"), ID_MODE_MYFINDER, g_wantWidget && g_myFinder });
        select(T(L"Show the devices"), c);
    }
    toggle(T(L"Tray icons show the device type"), ID_TRAY_DEVICE_ICONS, g_trayDeviceIcons, !g_wantWidget);
    section(T(L"On the taskbar"));
    {
        std::vector<panel::Choice> c;
        const UINT count = ARRAYSIZE(POSITION_OFFSETS);
        const int current = LoadTaskbarOffset();
        bool found = false;
        for (UINT i = 0; i < count; i++) {
            int px = POSITION_OFFSETS[i];
            c.push_back({ px ? TF(L"{px} px from the notification area", { { L"px", std::to_wstring(px) } })
                             : std::wstring(T(L"Next to the notification area")),
                          ID_POSITION_FIRST + i, px == current });
            found |= px == current;
        }
        c.push_back({ found ? std::wstring(T(L"Custom...")) : TF(L"Custom ({px} px)...", { { L"px", std::to_wstring(current) } }),
                      ID_POSITION_FIRST + count, !found });
        select(T(L"Position on the taskbar"), c, g_wantWidget);
    }
    if (widget::Vertical()) {
        select(T(L"Position on a vertical taskbar"),
               { { T(L"Automatic (keeps clear of app icons)"), ID_PLACE_AUTO, g_verticalPlace == widget::VerticalPlace::Auto },
                 { T(L"Top of the taskbar"), ID_PLACE_TOP, g_verticalPlace == widget::VerticalPlace::Top },
                 { T(L"Above the notification area"), ID_PLACE_TRAY, g_verticalPlace == widget::VerticalPlace::AboveTray },
                 { T(L"Bottom of the taskbar (moves the taskbar icons up, Windows 11)"), ID_PLACE_BOTTOM,
                   g_verticalPlace == widget::VerticalPlace::Bottom } });
    }
    {
        auto monitors = widget::OtherMonitors();
        if (monitors.size() > 31) monitors.resize(31);
        if (!monitors.empty()) {
            std::vector<panel::Choice> c{ { T(L"All monitors"), ID_MONITOR_ALL, g_widgetMonitor == L"all" },
                                          { T(L"Main monitor only"), ID_MONITOR_MAIN, g_widgetMonitor == L"main" } };
            bool found = g_widgetMonitor == L"all" || g_widgetMonitor == L"main";
            std::vector<std::wstring> ids;
            for (const auto& mo : monitors) ids.push_back(mo.id);
            int chosen = found ? -1 : widget::FindMonitor(ids, g_widgetMonitor);
            for (UINT i = 0; i < monitors.size(); i++)
                c.push_back({ TF(L"{monitor} only", { { L"monitor", monitors[i].label } }), ID_MONITOR_FIRST + i, (int)i == chosen });
            if (!found && chosen < 0) c.push_back({ T(L"Chosen monitor (not connected, shown on main)"), 0, true });
            select(T(L"Show the widget on"), c, g_wantWidget);
        }
    }
    toggle(T(L"Make room for other taskbar widgets"), ID_MAKE_ROOM, g_makeRoom, g_wantWidget);
    toggle(T(L"At the left end of the taskbar"), ID_FAR_LEFT, g_farLeft, g_wantWidget);
    toggle(T(L"Just before the taskbar apps"), ID_BEFORE_APPS, g_beforeApps, g_wantWidget);
    toggle(T(L"Next to the taskbar apps"), ID_AFTER_APPS, g_afterApps, g_wantWidget);
    if (!widget::Vertical()) {
        std::vector<panel::Choice> c;
        for (UINT i = 0; i < ARRAYSIZE(HEIGHT_OFFSETS); i++) {
            int px = HEIGHT_OFFSETS[i];
            c.push_back({ px < 0 ? TF(L"{px} px up", { { L"px", std::to_wstring(-px) } })
                          : px > 0 ? TF(L"{px} px down", { { L"px", std::to_wstring(px) } })
                                   : std::wstring(T(L"Centred")),
                          ID_HEIGHT_FIRST + i, px == g_heightOffset });
        }
        select(T(L"Height on the taskbar"), c, g_wantWidget);
    }
    if (g_displayFusionBars || widget::DisplayFusionRunning())
        toggle(T(L"Also on DisplayFusion taskbars"), ID_DISPLAYFUSION, g_displayFusionBars, g_wantWidget);
    section(T(L"Look"));
    toggle(T(L"Background behind taskbar text (for transparent taskbars)"), ID_WIDGET_BACKGROUND, g_widgetBackground, g_wantWidget);
    toggle(T(L"Icons above percentages (narrower)"), ID_STACKED, g_stacked, g_wantWidget);
    toggle(T(L"Show percent sign (%)"), ID_PERCENT_SIGN, g_showPercentSign, g_wantWidget);
    toggle(T(L"Ring style (icon inside a battery ring)"), ID_RING_STYLE, g_ringStyle, g_wantWidget);
    toggle(T(L"Switch to the ring style when there is no room"), ID_RING_CROWDED, g_ringWhenCrowded, g_wantWidget && !g_ringStyle);
    toggle(T(L"Animate charging devices"), ID_ANIMATE_CHARGING, g_animateCharging, g_wantWidget);
    toggle(T(L"Show connection icons (2.4 GHz, Bluetooth, USB)"), ID_CONNECTION_ICONS, g_connectionIcons, g_wantWidget);
    toggle(T(L"Show estimated time instead of % (when available)"), ID_RUNTIME_WIDGET, g_runtimeWidget, g_wantWidget);
    toggle(T(L"Show time to empty in the menu and tooltips"), ID_TRACK_EMPTY, g_trackEmpty, g_recordHistory);
    toggle(T(L"Brand colors (Razer green, Logitech blue, ...)"), ID_BRAND_COLORS, g_brandColors);
    {
        const wchar_t* names[] = { L"Off", L"Soft", L"Normal", L"Strong", L"Very strong" };
        std::vector<panel::Choice> c;
        for (UINT i = 0; i < std::size(kGlowSteps); i++) c.push_back({ T(names[i]), ID_GLOW_FIRST + i, kGlowSteps[i] == g_glow });
        select(T(L"Glow behind colored icons"), c, g_wantWidget && (g_brandColors || !g_deviceColors.empty()));
    }
    hint(T(L"To give a device its own color, right-click it in the Devices tab (or click its ... button) and pick Choose color."));
    if (g_windhawk) {  // experimental: only shown where Windhawk is installed or running
        section(T(L"Windhawk (experimental)"));
        toggle(T(L"Follow taskbar mods that move the clock"), ID_FOLLOW_WINDHAWK, g_followWindhawk, g_wantWidget);
        const auto mods = windhawk::TaskbarMods();
        std::wstring names;
        for (const auto& m : mods) names += (names.empty() ? L"" : L", ") + m.name;
        hint(mods.empty() ? std::wstring(T(L"Windhawk found, no taskbar mods turned on."))
                          : TF(L"Taskbar mods turned on: {mods}.", { { L"mods", names } }));
        if (windhawk::ModOn(mods, L"windows-11-taskbar-styler") && !g_widgetBackground)
            hint(T(L"With a see-through taskbar theme, Background behind taskbar text keeps the levels readable."));
        if (windhawk::ModOn(mods, L"taskbar-vertical"))
            hint(T(L"Vertical Taskbar: the strip uses its column layout; tell us on GitHub if it ends up in the wrong place."));
    }
    section(T(L"Card"));
    toggle(T(L"Show a card when the mouse rests on a device"), ID_HOVER_CARD, g_hoverCard, g_wantWidget);
    toggle(T(L"Show a chart in the card"), ID_HOVER_CHART, g_hoverChart, g_wantWidget && g_hoverCard && g_recordHistory);
    {
        std::vector<panel::Choice> c;
        for (UINT i = 0; i < std::size(kChartDays); i++)
            c.push_back({ kChartDays[i] == 1 ? std::wstring(T(L"Last 24 hours"))
                                             : TF(L"Last {days} days", { { L"days", std::to_wstring(kChartDays[i]) } }),
                          ID_CHART_DAYS_FIRST + i, kChartDays[i] == g_cardChartDays });
        select(T(L"Card chart period"), c, g_wantWidget && g_hoverCard && g_hoverChart && g_recordHistory);
    }

    // Devices
    page(L"Devices");
    toggle(T(L"Hide last known / asleep devices"), ID_HIDE_LAST_KNOWN, g_hideLastKnown);
    toggle(T(L"Keep last known battery for mice"), ID_KEEP_MOUSE_LAST_KNOWN, g_keepMouseLastKnown, g_hideLastKnown);
    toggle(T(L"Show disconnected devices"), ID_SHOW_DISCONNECTED, g_showDisconnectedDevices);
    toggle(T(L"Dim sleeping devices"), ID_DIM_SLEEPING, g_dimSleeping);
    toggle(T(L"Move to tray when no devices"), ID_TRAY_WHEN_EMPTY, g_trayWhenEmpty, g_wantWidget);
    section(T(L"Battery history"));
    toggle(T(L"Record battery history"), ID_RECORD_HISTORY, g_recordHistory);
    toggle(T(L"Click a device to open its history"), ID_CLICK_HISTORY, g_clickHistory);
    {
        std::vector<panel::Choice> c;
        for (UINT i = 0; i < std::size(kKeepDays); i++)
            c.push_back({ kKeepDays[i] == 0     ? std::wstring(T(L"All time"))
                          : kKeepDays[i] == 365 ? std::wstring(T(L"1 year"))
                                                : TF(L"{days} days", { { L"days", std::to_wstring(kKeepDays[i]) } }),
                          ID_KEEP_DAYS_FIRST + i, kKeepDays[i] == g_keepDays });
        select(T(L"Keep battery history"), c, g_recordHistory);
    }
    button(T(L"Device dashboard..."), ID_DASHBOARD);
    section(T(L"Battery tracking"));
    toggle(T(L"Time since charge"), ID_TRACK_SINCE, g_trackSince);
    toggle(T(L"Awake time (rough)"), ID_TRACK_AWAKE, g_trackAwake);
    hint(T(L"Right-click a device in the Devices tab to show or hide it, move it, rename it or set its own battery alert."));
    section(T(L"Device support"));
    toggle(T(L"Try to read unknown devices (experimental)"), ID_AUTO_DETECT, g_autoDetect);
    toggle(T(L"Headset controls (HeadsetControl)"), ID_HEADSET_CONTROLS, g_headsetControls);
    {
        std::vector<panel::Choice> c{ { T(L"Off"), ID_IDLE_OFF, g_idleMinutes == 0 } };
        for (UINT i = 0; i < ARRAYSIZE(controller_idle::kIntervals); i++) {
            int mins = controller_idle::kIntervals[i];
            c.push_back({ TF(L"After {minutes} minutes without input", { { L"minutes", std::to_wstring(mins) } }), ID_IDLE_FIRST + i,
                          mins == g_idleMinutes });
        }
        select(T(L"Disconnect idle Bluetooth controllers"), c);
    }
    hint(T(L"They stay paired: press the home button to reconnect"));

    // Alerts
    page(L"Alerts");
    {
        std::vector<panel::Choice> c{ { T(L"Off"), ID_LIMIT_OFF, g_chargeLimit == 0 } };
        for (UINT i = 0; i < (UINT)alerts::kChargeLimitCount; i++)
            c.push_back({ std::to_wstring(alerts::kChargeLimits[i]) + L"%", ID_LIMIT_FIRST + i, g_chargeLimit == alerts::kChargeLimits[i] });
        select(T(L"Notify when charged to (saves the battery)"), c);
    }
    toggle(T(L"Notify when fully charged"), ID_CHARGED_ALERT, g_chargedAlert);
    toggle(T(L"Warn again at 10% and 5%"), ID_TIERED_ALERTS, g_tieredAlerts);
    toggle(T(L"Warn when a battery won't last the day"), ID_SHORT_RUNTIME_ALERT, g_shortRuntimeAlert, g_recordHistory);
    hint(T(L"Low battery alerts are set per device: right-click a device in the Devices tab, then Battery alerts. The default is 15%."));
    return out;
}

// ---- worker thread ----------------------------------------------------------------------------

// `--demo`: one sample device of every brand instead of real ones, for screenshots and for checking the
// brand colors without owning the hardware. Keys, vendor ids and names are mixed on purpose, so every way
// of recognising a brand gets used.
std::vector<DeviceStatus> DemoDevices() {
    auto make = [](const wchar_t* key, const wchar_t* name, DeviceKind kind, int pct, unsigned short vid, bool charging) {
        DeviceStatus s;
        s.key = key;
        s.name = name;
        s.kind = kind;
        s.percent = pct;
        s.vid = vid;
        s.charging = charging;
        s.via = L"demo";
        return s;
    };
    std::vector<DeviceStatus> devices = {
        make(L"razer:demo", L"Razer DeathAdder V3 Pro", DeviceKind::Mouse, 78, 0x1532, false),
        make(L"demo:logi", L"Logitech G PRO X 2 LIGHTSPEED", DeviceKind::Headset, 64, 0x046D, false),
        make(L"steelseries:demo", L"SteelSeries Arctis Nova 7", DeviceKind::Headset, 55, 0, false),
        make(L"hsc:1b1c:0a6b", L"Corsair HS80 RGB Wireless", DeviceKind::Headset, 81, 0x1B1C, false),
        make(L"hyperx:demo", L"HyperX Cloud III Wireless", DeviceKind::Headset, 47, 0, false),
        make(L"rog:demo", L"ROG Harpe Ace", DeviceKind::Mouse, 90, 0, false),
        make(L"zowie:demo", L"ZOWIE EC2-CW", DeviceKind::Mouse, 66, 0x04A5, false),
        make(L"bt:demo-ps", L"Wireless Controller", DeviceKind::Gamepad, 38, 0x054C, false),
        make(L"xbox:demo", L"Xbox Wireless Controller", DeviceKind::Gamepad, 72, 0x045E, false),
        make(L"bt:demo-buds", L"Galaxy Buds3 Pro", DeviceKind::Headset, 59, 0, false),
        make(L"airpods:demo", L"AirPods Pro", DeviceKind::Headset, 85, 0, false),
        make(L"jabra:demo", L"Jabra Evolve2 65", DeviceKind::Headset, 23, 0x0B0E, false),
        make(L"jbl:demo", L"JBL Quantum 910", DeviceKind::Headset, 70, 0x0ECB, false),
        make(L"coolermaster:demo", L"Cooler Master MM712", DeviceKind::Mouse, 12, 0x2516, false),
        make(L"steam:demo", L"Steam Controller", DeviceKind::Gamepad, 50, 0x28DE, true),
        make(L"bt:demo-plain", L"Bluetooth Headphones", DeviceKind::Headset, 100, 0, true),  // charging at 100%: fully charged
    };
    DeviceStatus offline = make(L"demo:offline-receiver", L"Offline wireless headset", DeviceKind::Headset, -1, 0, false);
    offline.via = L"2.4 GHz receiver";
    offline.connected = false;
    devices.push_back(offline);  // hidden by default, shown when the opt-in setting is enabled
    return devices;
}

// A closer check of the next polls (see refresh_policy.h), handed to the worker for its next poll.
SRWLOCK g_monitorLock = SRWLOCK_INIT;
refresh_policy::Mode g_monitorRequest = refresh_policy::Mode::Idle;
std::set<std::wstring> g_monitorKeys;
std::set<std::wstring> g_awakeBeforeSleep;
DWORD g_displayState = 1;  // GUID_CONSOLE_DISPLAY_STATE: 0 off, 1 on, 2 dimmed

// Bluetooth connections (GUID_BLUETOOTH_HCI_EVENT) are reported only to windows that registered a
// handle to the radio.
struct BluetoothRadioWatch {
    HANDLE radio = nullptr;
    HDEVNOTIFY notify = nullptr;
};
std::vector<BluetoothRadioWatch> g_btRadioWatches;

void ClearBluetoothRadioWatches() {
    for (auto& w : g_btRadioWatches) {
        if (w.notify) UnregisterDeviceNotification(w.notify);
        if (w.radio) CloseHandle(w.radio);
    }
    g_btRadioWatches.clear();
}

void DropBluetoothRadioWatch(HANDLE radio) {
    for (auto it = g_btRadioWatches.begin(); it != g_btRadioWatches.end(); ++it) {
        if (it->radio != radio) continue;
        if (it->notify) UnregisterDeviceNotification(it->notify);
        if (it->radio) CloseHandle(it->radio);
        g_btRadioWatches.erase(it);
        return;
    }
}

void RefreshBluetoothRadioWatches() {
    ClearBluetoothRadioWatches();
    if (!g_hwnd) return;
    BLUETOOTH_FIND_RADIO_PARAMS params{ sizeof(params) };
    HANDLE radio = nullptr;
    HBLUETOOTH_RADIO_FIND find = BluetoothFindFirstRadio(&params, &radio);
    if (!find) return;
    do {
        DEV_BROADCAST_HANDLE filter{ sizeof(filter) };
        filter.dbch_devicetype = DBT_DEVTYP_HANDLE;
        filter.dbch_handle = radio;
        HDEVNOTIFY notify = RegisterDeviceNotificationW(g_hwnd, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);
        if (notify) {
            g_btRadioWatches.push_back({ radio, notify });
        } else {
            CloseHandle(radio);
        }
        radio = nullptr;
    } while (BluetoothFindNextRadio(find, &radio));
    BluetoothFindRadioClose(find);
}

std::set<std::wstring> AwakeDevices() {
    std::set<std::wstring> keys;
    for (const auto& [k, e] : g_entries)
        if (e.st.connected && !e.st.asleep) keys.insert(k);
    return keys;
}

std::set<std::wstring> DevicesWithLevel() {
    std::set<std::wstring> keys;
    for (const auto& [k, e] : g_entries)
        if (e.st.connected && e.st.percent >= 0) keys.insert(k);
    return keys;
}

void RequestMonitor(refresh_policy::Mode mode, std::set<std::wstring> keys) {
    AcquireSRWLockExclusive(&g_monitorLock);
    if (mode != refresh_policy::Mode::Arrival || g_monitorRequest != refresh_policy::Mode::Resume) {
        g_monitorRequest = mode;
        g_monitorKeys = std::move(keys);
    }
    ReleaseSRWLockExclusive(&g_monitorLock);
}

// A receiver busy with input reports can miss a single status query. One quick re-read is much cheaper
// than dimming the readout for a whole interval, so a poll with a device missing or without a level is
// repeated once and both results are merged, the fresher reading winning (PR #303).
std::vector<DeviceStatus> PollWithRetry() {
    std::vector<DeviceStatus> first = PollAllDevices();
    bool incomplete = first.empty();
    for (const auto& s : first)
        if (s.connected && !s.asleep && s.percent < 0 && s.levelText.empty()) incomplete = true;
    long known = g_lastCount.load();
    if (known > 0 && (long)first.size() < known) incomplete = true;
    if (!incomplete || (first.empty() && known == 0)) {
        g_lastCount = (long)first.size();
        return first;
    }
    if (WaitForSingleObject(g_stopEvt, 250) == WAIT_OBJECT_0) return first;
    std::vector<DeviceStatus> second = PollAllDevices();
    std::set<std::wstring> keys;
    for (const auto& s : second) keys.insert(s.key);
    for (const auto& s : first) {
        if (keys.count(s.key)) continue;
        second.push_back(s);
        keys.insert(s.key);
    }
    g_lastCount = (long)second.size();
    return second;
}

// --trace: one line per poll, so "the readout blinks" reports can be checked against what the
// receivers actually answered.
void TracePoll(const std::vector<DeviceStatus>& v) {
    if (!g_trace) return;
    std::wstring line = L"poll: " + std::to_wstring(v.size()) + L" device(s)";
    for (const auto& s : v) line += L"  [" + s.key + L" " + std::to_wstring(s.percent) + L"%" + (s.asleep ? L" asleep" : L"") + L"]";
    TraceText(line);
}

DWORD WINAPI Worker(LPVOID) {
    refresh_policy::Monitor monitor;
    monitor.BeginStartup();
    HANDLE events[2] = { g_stopEvt, g_refreshEvt };
    for (;;) {
        AcquireSRWLockExclusive(&g_monitorLock);
        refresh_policy::Mode request = std::exchange(g_monitorRequest, refresh_policy::Mode::Idle);
        std::set<std::wstring> keys = std::move(g_monitorKeys);
        g_monitorKeys.clear();
        ReleaseSRWLockExclusive(&g_monitorLock);
        if (request == refresh_policy::Mode::Resume) monitor.BeginResume(std::move(keys));
        else if (request == refresh_policy::Mode::Arrival) monitor.BeginArrival(std::move(keys));

        auto* v = new std::vector<DeviceStatus>(g_demo ? DemoDevices() : PollWithRetry());
        TracePoll(*v);
        DWORD delay = monitor.DelayAfterPoll(*v, g_pollIntervalMs);
        if (!PostMessageW(g_hwnd, WM_RESULTS, 0, (LPARAM)v)) delete v;
        DWORD wait = WaitForMultipleObjects(2, events, FALSE, delay);
        if (wait == WAIT_OBJECT_0) return 0;
        monitor.OnWaitFinished(wait == WAIT_TIMEOUT);
    }
}

void RefreshSoon(UINT ms) { SetTimer(g_hwnd, TIMER_DEBOUNCE, ms, nullptr); }
void RefreshAfterWake(UINT ms) { SetTimer(g_hwnd, TIMER_RESUME, ms, nullptr); }

LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == g_taskbarCreatedMsg && msg != 0) {  // Explorer restarted
        widget::Destroy();
        g_useWidget = false;
        g_alertIconAdded = false;
        KillTimer(g_hwnd, TIMER_ALERT_ICON);
        ReAddAll();
        Reconcile();
        return 0;
    }
    switch (msg) {
        case WM_RESULTS: {
            auto* v = reinterpret_cast<std::vector<DeviceStatus>*>(lp);
            OnResults(*v);
            delete v;
            UpdateIdleTargets();
            return 0;
        }
        case WM_IDLE_DISCONNECTED: {
            auto* n = reinterpret_cast<IdleNotice*>(lp);
            auto it = g_entries.find(n->key);
            if (it != g_entries.end())
                ShowNotification(it->second, T(L"Controller disconnected"),
                                 TF(L"Disconnected {name} after {minutes} min idle",
                                    { { L"name", n->name }, { L"minutes", std::to_wstring(n->minutes) } }));
            delete n;
            return 0;
        }
        case WM_HSC_RESULT:
            OnHeadsetSettingResult((hsc::ApplyResult*)lp);
            return 0;
        case WM_DEVICE_EVENT:
            RefreshSoon((UINT)lp);
            return 0;
        case WM_TRAY:
            switch (LOWORD(lp)) {
                case WM_CONTEXTMENU: panel::Toggle(); break;
                case NIN_SELECT:
                case NIN_KEYSELECT: {
                    // A device's own tray icon: left-click opens its history (when that option is on).
                    const UINT uid = HIWORD(lp);
                    auto it = std::find_if(g_entries.begin(), g_entries.end(),
                                           [uid](const auto& kv) { return kv.second.uid == uid && kv.second.added; });
                    if (g_clickHistory && it != g_entries.end()) panel::Toggle(panel::Tab::History, it->first);
                    else panel::Toggle();
                    break;
                }
            }
            return 0;
        case WM_WIDGET_CLICK: {
            // wParam: 1 + the strip item under a left-click, else 0; lParam: 1 for a left-click, 0 for a right-click.
            // Both open the panel; a left-click on a device opens its history with "Click a device to open its history".
            const std::wstring key = wp ? widget::KeyAt((int)wp - 1) : std::wstring();
            if (lp && g_clickHistory && !key.empty() && g_entries.count(key)) panel::Toggle(panel::Tab::History, key);
            else panel::Toggle();
            return 0;
        }
        case WM_ENDSESSION:  // sign-out / shutdown / installer restart manager
            if (wp) DestroyWindow(h);
            return 0;
        case WM_DEVICECHANGE: {
            auto* hdr = reinterpret_cast<const DEV_BROADCAST_HDR*>(lp);
            bool handle = hdr && hdr->dbch_devicetype == DBT_DEVTYP_HANDLE;
            if (wp == DBT_DEVICEARRIVAL || wp == DBT_DEVICEREMOVECOMPLETE) {
                if (hdr && hdr->dbch_devicetype == DBT_DEVTYP_DEVICEINTERFACE) {
                    auto* iface = reinterpret_cast<const DEV_BROADCAST_DEVICEINTERFACE_W*>(lp);
                    if (iface->dbcc_classguid == GUID_BTHPORT_DEVICE_INTERFACE) RefreshBluetoothRadioWatches();
                    else if (wp == DBT_DEVICEARRIVAL) RequestMonitor(refresh_policy::Mode::Arrival, DevicesWithLevel());
                }
                if (handle && wp == DBT_DEVICEREMOVECOMPLETE)
                    DropBluetoothRadioWatch(reinterpret_cast<const DEV_BROADCAST_HANDLE*>(lp)->dbch_handle);
                RefreshSoon(2500);
                for (auto& src : g_sources) src->DevicesChanged();
            } else if (handle && (wp == DBT_DEVICEQUERYREMOVE || wp == DBT_DEVICEREMOVEPENDING)) {
                // Let the radio go: an open handle would block its removal.
                DropBluetoothRadioWatch(reinterpret_cast<const DEV_BROADCAST_HANDLE*>(lp)->dbch_handle);
            } else if (handle && wp == DBT_DEVICEQUERYREMOVEFAILED) {
                RefreshBluetoothRadioWatches();
            } else if (handle && wp == DBT_CUSTOMEVENT) {
                auto* bh = reinterpret_cast<const DEV_BROADCAST_HANDLE*>(lp);
                // HCI_CONNECTION_TYPE_*: 1 classic (ACL), 2 the voice link of a call (SCO), 3 Bluetooth LE.
                constexpr UCHAR kHciAcl = 1, kHciSco = 2;
                BTH_HCI_EVENT_INFO info{};
                if (bh->dbch_eventguid == GUID_BLUETOOTH_HCI_EVENT &&
                    bh->dbch_size >= offsetof(DEV_BROADCAST_HANDLE, dbch_data) + sizeof(info)) {
                    memcpy(&info, bh->dbch_data, sizeof(info));
                    if (info.connectionType != kHciSco) {
                        // A Bluetooth headset reports its level a few seconds after it connects.
                        if (info.connected && info.connectionType == kHciAcl)
                            RequestMonitor(refresh_policy::Mode::Arrival, DevicesWithLevel());
                        RefreshSoon(2500);
                    }
                }
            }
            return TRUE;
        }
        case WM_POWERBROADCAST:
            if (wp == PBT_APMSUSPEND) {
                g_awakeBeforeSleep = AwakeDevices();
            } else if (wp == PBT_APMRESUMEAUTOMATIC) {
                RefreshAfterWake(5000);
                for (auto& src : g_sources) src->DevicesChanged();  // handles go stale over sleep
            } else if (wp == PBT_POWERSETTINGCHANGE && lp) {
                // Modern Standby may not report a suspend / resume: the display turning off and on stands in.
                auto* ps = reinterpret_cast<const POWERBROADCAST_SETTING*>(lp);
                if (ps->PowerSetting == kConsoleDisplayStateGuid && ps->DataLength >= sizeof(DWORD)) {
                    DWORD state = *reinterpret_cast<const DWORD*>(ps->Data);
                    if (g_displayState != 0 && state == 0) g_awakeBeforeSleep = AwakeDevices();
                    else if (g_displayState == 0 && state != 0) RefreshAfterWake(3000);
                    g_displayState = state;
                }
            }
            return TRUE;
        case WM_TIMER:
            if (wp == TIMER_DEBOUNCE) { KillTimer(h, TIMER_DEBOUNCE); SetEvent(g_refreshEvt); }
            if (wp == TIMER_RESUME) {
                KillTimer(h, TIMER_RESUME);
                RequestMonitor(refresh_policy::Mode::Resume, std::move(g_awakeBeforeSleep));
                g_awakeBeforeSleep.clear();
                SetEvent(g_refreshEvt);
            }
            if (wp == TIMER_WIDGET) { Reconcile(); updates::Tick(h); }
            if (wp == TIMER_ALERT_ICON) {
                KillTimer(h, TIMER_ALERT_ICON);
                if (g_alertIconAdded) { TrayDelete(ALERT_ICON_ID); g_alertIconAdded = false; }
            }
            return 0;
        case WM_SETTINGCHANGE:
            if (lp && !lstrcmpW((LPCWSTR)lp, L"ImmersiveColorSet")) {
                bool light = ReadLightTaskbar();
                if (light != g_lightTaskbar) { g_lightTaskbar = light; ApplyMenuTheme(light); RedrawAll(); widget::SetLightTheme(light); }
                else widget::RefreshAccent();  // accent on the taskbar turned on / off, or a new accent colour
            }
            return 0;
        case WM_DESTROY:
            updates::Shutdown();
            KillTimer(h, TIMER_DEBOUNCE);
            KillTimer(h, TIMER_RESUME);
            KillTimer(h, TIMER_WIDGET);
            KillTimer(h, TIMER_ALERT_ICON);
            if (g_alertIconAdded) { TrayDelete(ALERT_ICON_ID); g_alertIconAdded = false; }
            widget::Destroy();
            dashboard::Close();
            battery_intelligence::Shutdown();
            for (auto& src : g_sources) src->Stop();
            SavePrefsIfDirty();
            SetEvent(g_stopEvt);
            if (g_worker) WaitForSingleObject(g_worker, 5000);
            ShutdownDevices();
            for (auto& [k, e] : g_entries) {
                if (e.added) TrayDelete(e.uid);
                if (e.icon) DestroyIcon(e.icon);
            }
            if (g_placeholder) TrayDelete(PLACEHOLDER_ID);
            DeleteFileW(StatusSnapshotPath().c_str());  // so external tools see the app is gone right away
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// `KJ-BatteryHub.exe --list` prints what it finds, `--dump` every HID collection.
// What `--text` prints (PR #369): the taskbar widget's content as one line, for status bars such as YASB.
// Same order, hidden devices and low-battery rule as the widget (settings are read from the registry).
// A one-shot run has no memory of earlier values, so a device that is asleep right now shows "?".
std::wstring ListAsText(const std::vector<DeviceStatus>& list) {
    g_hideLastKnown = LoadHideLastKnown();
    LoadHidden();
    LoadOrder();
    g_entries.clear();
    for (const auto& s : list) g_entries[s.key].st = s;
    std::vector<WidgetItem> items;
    for (const TrayEntry* e : OrderedEntries(true)) {
        WidgetItem it;
        it.kind = e->st.kind;
        it.percent = e->st.connected ? e->st.percent : -1;
        if (e->st.percent >= 0) it.text = e->st.levelText;
        it.charging = e->st.connected && !e->st.asleep && e->st.charging;
        it.dim = ShouldDim(e->st);
        it.low = !it.charging && it.percent >= 0 && it.percent <= LOW_BATTERY;
        it.bluetooth = e->st.via == L"Bluetooth";
        items.push_back(it);
    }
    return widget::ItemsToText(items);
}

int ListToConsole(bool dump, bool text = false) {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!out || out == INVALID_HANDLE_VALUE) {
        if (AttachConsole(ATTACH_PARENT_PROCESS)) out = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    }
    auto write = [&](const std::wstring& s) {
        int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
        std::string u(n, 0);
        WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), u.data(), n, nullptr, nullptr);
        DWORD w;
        WriteFile(out, u.data(), (DWORD)u.size(), &w, nullptr);
    };
    if (dump) {
        // Also saved to a file: PowerShell does not wait for this windowed exe, so console output can end up
        // after the prompt or get lost, and a double-click has no console at all.
        std::wstring text = DumpHidCollections();
        wchar_t path[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, path);
        wcscat_s(path, L"BatteryHub-dump.txt");
        HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            std::wstring crlf;
            for (wchar_t ch : text) crlf += ch == L'\n' ? std::wstring(L"\r\n") : std::wstring(1, ch);
            int n = WideCharToMultiByte(CP_UTF8, 0, crlf.c_str(), (int)crlf.size(), nullptr, 0, nullptr, nullptr);
            std::string u = "\xEF\xBB\xBF" + std::string(n, 0);  // UTF-8 byte order mark, so Notepad shows it right
            WideCharToMultiByte(CP_UTF8, 0, crlf.c_str(), (int)crlf.size(), u.data() + 3, n, nullptr, nullptr);
            DWORD w;
            WriteFile(f, u.data(), (DWORD)u.size(), &w, nullptr);
            CloseHandle(f);
        }
        if (out && out != INVALID_HANDLE_VALUE) {
            write(text);
            write(std::wstring(L"\nAlso saved to ") + path + L"\n");
        } else {
            ShellExecuteW(nullptr, L"open", path, nullptr, nullptr, SW_SHOWNORMAL);  // no console: show the file
        }
        return 0;
    }
    auto list = PollAllDevices();
    list.erase(std::remove_if(list.begin(), list.end(), [](const DeviceStatus& s) { return s.unsupported; }), list.end());  // menu-only entries
    if (text) {
        std::wstring line = ListAsText(list);
        if (!line.empty()) write(line + L"\n");
        return 0;
    }
    if (list.empty()) write(L"No devices with battery info found.\n");
    for (auto& s : list) {
        Accent accent = BrandOf(s);
        std::wstring line = s.name + L"  [" + s.via + L"]  " +
                            (accent != Accent::None ? L"{" + std::wstring(StyleOf(accent).name) + L"}  " : L"");
        if (!s.connected) line += L"off / not connected";
        else if (s.asleep) line += L"asleep";
        else if (!s.levelText.empty()) line += s.levelText;
        else if (s.percent >= 0) line += std::to_wstring(s.percent) + L"%";
        else line += L"unknown";
        if (!s.detail.empty()) line += L" (" + s.detail + L")";
        if (s.full || (s.charging && s.percent >= 100)) line += L", fully charged";
        else if (s.charging) line += L", charging";
        if (!s.note.empty() && s.percent < 0) line += L", " + s.note;
        if (s.millivolts) line += L", " + std::to_wstring(s.millivolts) + L" mV";
        write(line + L"   (" + s.key + L")\n");
    }
    ShutdownDevices();
    return 0;
}

// Machine-readable device list, shared with the Linux entry point (src/json_output.h).
int ListJson() {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!out || out == INVALID_HANDLE_VALUE) {
        if (AttachConsole(ATTACH_PARENT_PROCESS))
            out = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    }
    auto devices = PollAllDevices();
    devices.erase(std::remove_if(devices.begin(), devices.end(), [](const DeviceStatus& s) { return s.unsupported; }),
                  devices.end());  // menu-only entries
    std::string text = DevicesToJson(devices);  // UTF-8
    if (out && out != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(out, text.data(), (DWORD)text.size(), &written, nullptr);
    }
    ShutdownDevices();
    return 0;
}

}  // namespace

// `--events [seconds]` prints the push events the listeners see (default 60 s), so a contributor can
// check that a device sends them before relying on them (PR #535).
int EventsToConsole(const wchar_t* args) {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!out || out == INVALID_HANDLE_VALUE) {
        if (AttachConsole(ATTACH_PARENT_PROCESS)) out = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    }
    auto write = [out](const std::wstring& s) {
        std::wstring line = s + L"\n";
        int n = WideCharToMultiByte(CP_UTF8, 0, line.c_str(), (int)line.size(), nullptr, 0, nullptr, nullptr);
        std::string u(n, 0);
        WideCharToMultiByte(CP_UTF8, 0, line.c_str(), (int)line.size(), u.data(), n, nullptr, nullptr);
        DWORD w;
        WriteFile(out, u.data(), (DWORD)u.size(), &w, nullptr);
    };

    // Logitech receivers send connection events only while their "wireless" notification flag is set.
    // Read it (a register read, like the battery queries; never written) so the output says why nothing arrives.
    for (const HidColl& c : EnumHid()) {
        if (c.vid != 0x046D || c.page() != 0xFF00 || c.usage() != 0x0001 || c.outLen() != 7) continue;
        HidDev d;
        if (!d.Open(c)) continue;
        BYTE req[7];
        hidpp::NotificationFlagsRequest(req);
        d.Flush();
        std::wstring state = L"no answer (not a receiver?)";
        if (d.Write(std::vector<BYTE>(req, req + 7))) {
            std::vector<BYTE> r;
            for (ULONGLONG end = GetTickCount64() + 500; GetTickCount64() < end;) {
                std::uint32_t flags = 0;
                if (d.Read(r, 50) > 0 && hidpp::ParseNotificationFlags(r.data(), r.size(), flags)) {
                    state = (flags & hidpp::kWirelessNotifications)
                                ? L"on"
                                : L"OFF (connection events need G HUB, Options+ or Solaar to switch them on)";
                    break;
                }
            }
        }
        write(L"receiver " + Hex4(c.vid) + L":" + Hex4(c.pid) + L" wireless notifications: " + state);
    }

    // The same listener the app runs, with a sink that prints instead of polling.
    struct ConsoleSink final : IRefreshSink {
        std::function<void(const std::wstring&)> write;
        void RequestRefresh(std::uint32_t delayMs) override {
            write(L"  => refresh requested (in " + std::to_wstring(delayMs) + L" ms)");
        }
    } sink;
    sink.write = write;
    HidEventListener listener(HidEventDecoders(), write);
    if (!listener.Start(sink)) return 1;
    int seconds = (int)wcstol(wcsstr(args, L"--events") + 8, nullptr, 10);
    if (seconds <= 0) seconds = 60;
    write(L"listening for " + std::to_wstring(seconds) + L" s: switch a wireless device off and on...");
    Sleep((DWORD)seconds * 1000);
    listener.Stop();
    return 0;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmdLine, int) {
    app_identity::ImportOldData();  // 1.2.x settings and history, once
    if (cmdLine && wcsstr(cmdLine, L"--events")) return EventsToConsole(cmdLine);
    if (cmdLine && wcsstr(cmdLine, L"--json")) return ListJson();
    if (cmdLine && wcsstr(cmdLine, L"--help")) {
        ui::Message(nullptr,
                    L"KJ-BatteryHub options:\n\n"
                    L"--list   Print devices and battery levels\n"
                    L"--json   Print a JSON array of devices and battery levels\n"
                    L"--dump   Print every HID collection and device\n"
                    L"--events Print push events from wireless receivers (60 s)\n"
                    L"--report Open the \"Request support for a device\" window\n"
                    L"--report-bug Open the bug report form on GitHub\n"
                    L"--demo   Show sample devices\n"
                    L"--trace  Log every poll to %TEMP%\\kj-batteryhub-trace.log\n"
                    L"--quit   Quit a running instance",
                    L"KJ-BatteryHub", MB_OK | MB_ICONINFORMATION);
        return 0;
    }
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    int applyResult = argv ? updates::RunApplyMode(argc, argv) : -1;
    if (argv) LocalFree(argv);
    if (applyResult >= 0) return applyResult;
    if (cmdLine && wcsstr(cmdLine, L"--list")) return ListToConsole(false);
    if (cmdLine && wcsstr(cmdLine, L"--text")) return ListToConsole(false, true);
    if (cmdLine && wcsstr(cmdLine, L"--dump")) return ListToConsole(true);
    if (cmdLine && wcsstr(cmdLine, L"--report-bug")) {  // the bug report form, filled in, in the browser
        report::ShowBug(inst, nullptr, PollAllDevices(), {});
        return 0;
    }
    if (cmdLine && wcsstr(cmdLine, L"--report")) {  // the "Request support for a device" window on its own
        i18n::Init();
        report::Show(inst, nullptr);
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (report::PreTranslate(&msg)) continue;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return 0;
    }
    if (cmdLine && wcsstr(cmdLine, L"--quit")) {  // used by the installer before upgrading/uninstalling
        if (HWND w = FindWindowW(L"WirelessBatteryWnd", nullptr)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(w, &pid);
            HANDLE running = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
            if (!running) return 1;
            PostMessageW(w, WM_CLOSE, 0, 0);
            DWORD exited = WaitForSingleObject(running, 30000);
            CloseHandle(running);
            if (exited != WAIT_OBJECT_0) return 1;
        }
        return 0;
    }
    g_inst = inst;
    g_demo = cmdLine && wcsstr(cmdLine, L"--demo");
    g_trace = cmdLine && wcsstr(cmdLine, L"--trace");
    {
        int n = 0;
        wchar_t** args = CommandLineToArgvW(GetCommandLineW(), &n);
        for (int i = 1; args && i + 1 < n; i++)
            if (!wcscmp(args[i], L"--panel-shots")) g_panelShots = args[i + 1];
            else if (!wcscmp(args[i], L"--strip-shot")) g_stripShot = args[i + 1];
        if (args) LocalFree(args);
    }
    const bool shots = !g_panelShots.empty() || !g_stripShot.empty();

    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\WirelessBatteryTray");
    if (GetLastError() == ERROR_ALREADY_EXISTS && !shots) return 0;  // pictures may be taken beside a running copy
    updates::Initialize();

    g_lightTaskbar = ReadLightTaskbar();
    ApplyMenuTheme(g_lightTaskbar);
    g_taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"WirelessBatteryWnd";
    RegisterClassExW(&wc);
    // A hidden top-level window (not message-only) so it receives the TaskbarCreated broadcast.
    g_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, kAppName, WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    if (!g_hwnd) return 1;

    DEV_BROADCAST_DEVICEINTERFACE_W filter{ sizeof(filter) };
    filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    filter.dbcc_classguid = GUID_DEVINTERFACE_HID;
    HDEVNOTIFY notify = RegisterDeviceNotificationW(g_hwnd, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);
    // Bluetooth radios coming and going, and the connections on each one.
    filter.dbcc_classguid = GUID_BTHPORT_DEVICE_INTERFACE;
    HDEVNOTIFY radioNotify = RegisterDeviceNotificationW(g_hwnd, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);
    RefreshBluetoothRadioWatches();
    HPOWERNOTIFY displayNotify =
        RegisterPowerSettingNotification(g_hwnd, &kConsoleDisplayStateGuid, DEVICE_NOTIFY_WINDOW_HANDLE);

    g_refreshEvt = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_stopEvt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_wantWidget = LoadWidgetMode();
    g_myFinder = LoadBoolSetting(L"MyFinderWidget", false);
    widget::SetMyFinder(g_myFinder);
    g_hideLastKnown = LoadHideLastKnown();
    g_keepMouseLastKnown = LoadBoolSetting(L"KeepMouseLastKnown", false);
    g_autoDetect = LoadBoolSetting(L"AutoDetect", false);
    SetAutoDetectEnabled(g_autoDetect);
    g_headsetControls = LoadBoolSetting(L"HeadsetControls", false);
    g_trayWhenEmpty = LoadTrayWhenEmpty();
    g_showDisconnectedDevices = LoadShowDisconnectedDevices();
    g_dimSleeping = LoadDimSleeping();
    g_recordHistory = LoadRecordHistory();
    g_clickHistory = LoadBoolSetting(L"ClickOpensHistory", true);
    g_chargeLimit = LoadChargeLimit();
    g_shortRuntimeAlert = LoadBoolSetting(L"ShortRuntimeAlert", true);
    g_chargedAlert = LoadBoolSetting(L"ChargedAlert", true);
    g_tieredAlerts = LoadBoolSetting(L"TieredAlerts", true);
    g_hoverCard = LoadBoolSetting(L"HoverCard", true);
    g_hoverChart = LoadBoolSetting(L"HoverCardChart", true);
    g_cardChartDays = LoadCardChartDays();
    widget::SetCardChartDays(g_cardChartDays);
    widget::SetCardOptions(g_hoverCard, g_hoverChart);
    g_trackSince = LoadTrackSince();
    g_trackAwake = LoadTrackAwake();
    g_trackEmpty = LoadTrackEmpty();
    g_runtimeWidget = LoadRuntimeWidget();
    g_trayDeviceIcons = LoadBoolSetting(L"TrayDeviceIcons", false);
    g_animateCharging = LoadBoolSetting(L"AnimateCharging", false);
    widget::SetAnimateCharging(g_animateCharging);
    g_widgetBackground = LoadWidgetBackground();
    g_brandColors = LoadBrandColors();
    g_glow = LoadGlow();
    widget::SetGlow(g_glow);
    g_windhawk = windhawk::Found();
    g_followWindhawk = LoadBoolSetting(L"FollowWindhawk", true);
    widget::SetFollowXamlTray(g_followWindhawk && g_windhawk);
    g_stacked = LoadStacked();
    g_makeRoom = LoadMakeRoom();
    widget::SetMakeRoom(g_makeRoom);
    g_farLeft = LoadFarLeft();
    g_pollIntervalMs = LoadPollSeconds() * 1000;
    widget::SetStacked(g_stacked);
    g_showPercentSign = LoadShowPercentSign();
    widget::SetShowPercentSign(g_showPercentSign);
    g_ringStyle = LoadRingStyle();
    widget::SetRingStyle(g_ringStyle);
    g_connectionIcons = LoadConnectionIcons();
    widget::SetConnectionIcons(g_connectionIcons);
    g_verticalPlace = LoadVerticalPlace();
    widget::SetVerticalPlace(g_verticalPlace);
    widget::SetFarLeft(g_farLeft);
    g_beforeApps = LoadBeforeApps() && !g_farLeft;
    widget::SetBeforeApps(g_beforeApps);
    g_afterApps = LoadAfterApps() && !g_farLeft && !g_beforeApps;
    widget::SetAfterApps(g_afterApps);
    g_ringWhenCrowded = LoadRingWhenCrowded();
    widget::SetRingWhenCrowded(g_ringWhenCrowded);
    g_heightOffset = LoadHeightOffset();
    widget::SetHeightOffset(g_heightOffset);
    widget::SetBackground(g_widgetBackground);  // remembered by the widget across re-creation
    i18n::Init();
    g_widgetMonitor = LoadWidgetMonitor();
    g_displayFusionBars = LoadBoolSetting(L"DisplayFusionTaskbars", false);
    widget::SetDisplayFusionTaskbars(g_displayFusionBars);
    widget::SetMonitorChoice(g_widgetMonitor);
    LoadHidden();
    LoadOrder();
    LoadAliases();
    LoadDeviceColors();
    LoadAlertThresholds();
    g_idleMinutes = LoadIdleMinutes();
    device_prefs::Load();  // per-device icon, warning level, joined connections, battery only
    g_keepDays = LoadKeepDays();
    // Set before loading, so older readings are not loaded at all. Never chosen (first run, or an update from
    // a version that kept everything): load all, and keep all if there is older history than the default
    // would keep, so an update never deletes anyone's readings; otherwise the default.
    battery_history::SetKeepDays(g_keepDays < 0 ? 0 : g_keepDays);
    battery_history::Initialize(g_demo);
    if (g_keepDays < 0 && !g_demo) {
        g_keepDays = battery_history::ExpiredWith(battery_history::kDefaultKeepDays) ? 0 : battery_history::kDefaultKeepDays;
        SaveKeepDays(g_keepDays);
        battery_history::SetKeepDays(g_keepDays);
    } else if (g_keepDays < 0) {
        g_keepDays = battery_history::kDefaultKeepDays;
    }
    battery_intelligence::Initialize(g_demo);
    panel::Host host;
    host.devices = PanelDevices;
    host.unsupported = [] { return g_unsupported; };
    host.settings = PanelSettings;
    host.command = [](UINT cmd) { RunCommand(cmd ? cmd : (UINT)ID_REPORT); };
    host.deviceActions = PanelDeviceActions;
    host.footer = PanelFooter;
    host.refresh = [] { SetEvent(g_refreshEvt); };
    host.historyWindow = OpenHistoryWindow;
    host.quit = [] { DestroyWindow(g_hwnd); };
    panel::Init(inst, host);
    if (!shots) {
        Reconcile();
        UpdatePlaceholder();  // something to click on until the first poll finishes
    }
    SetTimer(g_hwnd, TIMER_WIDGET, 1000, nullptr);
    g_worker = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
    if (!g_demo && !shots) {
        g_sources.push_back(std::make_unique<HidEventListener>(HidEventDecoders()));
        auto idle = std::make_unique<controller_idle::Disconnector>(
            [](const std::wstring& key, const std::wstring& name, int minutes) {
                auto* n = new IdleNotice{ key, name, minutes };
                if (!PostMessageW(g_hwnd, WM_IDLE_DISCONNECTED, 0, (LPARAM)n)) delete n;
            },
            [](const std::wstring& line) { TraceText(line); });
        g_idle = idle.get();
        g_sources.push_back(std::move(idle));
        for (auto& src : g_sources) src->Start(g_refreshSink);
    }

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (report::PreTranslate(&m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    // drain results posted after shutdown started
    while (PeekMessageW(&m, nullptr, WM_RESULTS, WM_RESULTS, PM_REMOVE)) delete reinterpret_cast<std::vector<DeviceStatus>*>(m.lParam);
    while (PeekMessageW(&m, nullptr, WM_IDLE_DISCONNECTED, WM_IDLE_DISCONNECTED, PM_REMOVE)) delete reinterpret_cast<IdleNotice*>(m.lParam);
    if (notify) UnregisterDeviceNotification(notify);
    if (radioNotify) UnregisterDeviceNotification(radioNotify);
    ClearBluetoothRadioWatches();
    if (displayNotify) UnregisterPowerSettingNotification(displayNotify);
    if (g_worker) CloseHandle(g_worker);
    ReleaseMutex(mutex);
    return 0;
}
