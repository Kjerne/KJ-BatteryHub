#include "ui_dialog.h"

#include <dwmapi.h>

#include <algorithm>

#include "i18n.h"
#include "theme.h"

namespace {

using namespace theme;

const wchar_t kClass[] = L"KJBatteryHubDialog";

struct State {
    std::wstring heading, text;
    std::vector<ui::Button> buttons;
    ui::Icon icon = ui::Icon::None;
    int cancelId = 0;
    int result = 0;
    bool done = false;
    int focus = 0;     // index of the focused button
    int hover = -1, pressed = -1;
    UINT dpi = 96;
    HFONT body = nullptr, bold = nullptr, glyphs = nullptr;
    std::vector<RECT> buttonRects;
    RECT iconRect{}, headingRect{}, textRect{};
    int footerTop = 0;
};

int Px(const State& s, int v) { return MulDiv(v, (int)s.dpi, 96); }

HFONT MakeFont(UINT dpi, int px, int weight, const wchar_t* face) {
    return CreateFontW(-MulDiv(px, (int)dpi, 96), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
}

UINT DpiAt(POINT pt) {
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    UINT dpiX = 96, dpiY = 96;
    using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    if (HMODULE shcore = LoadLibraryExW(L"shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
        if (auto fn = (GetDpiForMonitorFn)GetProcAddress(shcore, "GetDpiForMonitor")) fn(mon, 0, &dpiX, &dpiY);
    return dpiX ? dpiX : 96;
}

SIZE Measure(HDC dc, HFONT font, const std::wstring& text, int maxW) {
    if (text.empty()) return { 0, 0 };
    HGDIOBJ old = SelectObject(dc, font);
    RECT r{ 0, 0, maxW, 0 };
    DrawTextW(dc, text.c_str(), (int)text.size(), &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX | DT_EXPANDTABS);
    SelectObject(dc, old);
    return { r.right, r.bottom };
}

// Lays the dialog out for its dpi and returns the client size.
SIZE Layout(State& s) {
    HDC dc = GetDC(nullptr);
    const int pad = Px(s, 20), gap = Px(s, 8), textMax = Px(s, 380);
    const int iconW = s.icon == ui::Icon::None ? 0 : Px(s, 32) + Px(s, 14);
    SIZE head = Measure(dc, s.bold, s.heading, textMax);
    SIZE body = Measure(dc, s.body, s.text, textMax);
    // buttons: at least 84 px wide, 16 px either side of the label
    const int btnH = Px(s, 30);
    std::vector<int> widths;
    int buttonsW = 0;
    HGDIOBJ old = SelectObject(dc, s.body);
    for (const auto& b : s.buttons) {
        SIZE t{};
        GetTextExtentPoint32W(dc, b.label.c_str(), (int)b.label.size(), &t);
        widths.push_back(std::max(Px(s, 84), (int)t.cx + Px(s, 32)));
        buttonsW += widths.back();
    }
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    buttonsW += gap * (int)(widths.empty() ? 0 : widths.size() - 1);

    const int textW = std::max(head.cx, body.cx);
    const int W = std::max(pad + iconW + textW + pad, pad + buttonsW + pad);
    int y = pad;
    const int textX = pad + iconW;
    s.iconRect = { pad, y, pad + Px(s, 32), y + Px(s, 32) };
    if (head.cy) {
        s.headingRect = { textX, y, textX + textMax, y + head.cy };
        y += head.cy + (body.cy ? Px(s, 6) : 0);
    }
    s.textRect = { textX, y, textX + textMax, y + body.cy };
    y += body.cy;
    y = std::max(y, s.icon == ui::Icon::None ? y : (int)s.iconRect.bottom);
    y += pad;
    s.footerTop = y;
    y += Px(s, 14);
    s.buttonRects.clear();
    int x = W - pad - buttonsW;
    for (int w : widths) {
        s.buttonRects.push_back({ x, y, x + w, y + btnH });
        x += w + gap;
    }
    y += btnH + Px(s, 14);
    return { W, y };
}

void Round(HDC dc, const RECT& r, int radius, COLORREF fill, COLORREF border) {
    HBRUSH b = CreateSolidBrush(fill);
    HPEN p = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, radius, radius);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(b);
    DeleteObject(p);
}

void Paint(HWND h, State& s) {
    PAINTSTRUCT ps;
    HDC screen = BeginPaint(h, &ps);
    RECT rc;
    GetClientRect(h, &rc);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, rc.right, rc.bottom);
    HGDIOBJ oldBmp = SelectObject(dc, bmp);
    HBRUSH bg = CreateSolidBrush(kSurface);
    FillRect(dc, &rc, bg);
    DeleteObject(bg);
    // the button strip, a shade darker, like a dialog's footer
    RECT footer{ 0, s.footerTop, rc.right, rc.bottom };
    HBRUSH fb = CreateSolidBrush(Mix(kSurface, RGB(0, 0, 0), 0.25f));
    FillRect(dc, &footer, fb);
    DeleteObject(fb);
    RECT line{ 0, s.footerTop, rc.right, s.footerTop + 1 };
    HBRUSH lb = CreateSolidBrush(kOutline);
    FillRect(dc, &line, lb);
    DeleteObject(lb);
    SetBkMode(dc, TRANSPARENT);

    if (s.icon != ui::Icon::None) {
        const wchar_t glyph = s.icon == ui::Icon::Info ? 0xE946 : s.icon == ui::Icon::Warning ? 0xE7BA : 0xE9CE;
        SelectObject(dc, s.glyphs);
        SetTextColor(dc, s.icon == ui::Icon::Warning ? kError : kAccent);
        RECT ir = s.iconRect;
        DrawTextW(dc, &glyph, 1, &ir, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    if (!s.heading.empty()) {
        SelectObject(dc, s.bold);
        SetTextColor(dc, kOnSurface);
        RECT r = s.headingRect;
        DrawTextW(dc, s.heading.c_str(), (int)s.heading.size(), &r, DT_WORDBREAK | DT_NOPREFIX);
    }
    if (!s.text.empty()) {
        SelectObject(dc, s.body);
        SetTextColor(dc, s.heading.empty() ? kOnSurface : kMuted);
        RECT r = s.textRect;
        DrawTextW(dc, s.text.c_str(), (int)s.text.size(), &r, DT_WORDBREAK | DT_NOPREFIX | DT_EXPANDTABS);
    }
    SelectObject(dc, s.body);
    for (size_t i = 0; i < s.buttonRects.size(); i++) {
        const bool focused = (int)i == s.focus, hot = (int)i == s.hover, down = (int)i == s.pressed && hot;
        COLORREF fill = down ? kPressed : hot ? kButtonHover : kButton;
        Round(dc, s.buttonRects[i], Px(s, 8), fill, focused ? kAccent : kOutline);
        SetTextColor(dc, focused ? kAccent : kOnSurface);
        RECT r = s.buttonRects[i];
        DrawTextW(dc, s.buttons[i].label.c_str(), (int)s.buttons[i].label.size(), &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    BitBlt(screen, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
    EndPaint(h, &ps);
}

int ButtonAt(const State& s, POINT p) {
    for (size_t i = 0; i < s.buttonRects.size(); i++)
        if (PtInRect(&s.buttonRects[i], p)) return (int)i;
    return -1;
}

// The window is destroyed by Ask() once the owner is enabled again, so Windows hands the focus back to it.
void Finish(HWND, State& s, int id) {
    s.result = id;
    s.done = true;
}

LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    auto* s = reinterpret_cast<State*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        s = reinterpret_cast<State*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)s);
    }
    if (!s) return DefWindowProcW(h, msg, wp, lp);
    switch (msg) {
        case WM_PAINT: Paint(h, *s); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_MOUSEMOVE: {
            int k = ButtonAt(*s, POINT{ (short)LOWORD(lp), (short)HIWORD(lp) });
            if (k != s->hover) {
                s->hover = k;
                InvalidateRect(h, nullptr, FALSE);
                TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, h, 0 };
                TrackMouseEvent(&tme);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            s->hover = -1;
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        case WM_LBUTTONDOWN:
            s->pressed = ButtonAt(*s, POINT{ (short)LOWORD(lp), (short)HIWORD(lp) });
            if (s->pressed >= 0) { s->focus = s->pressed; SetCapture(h); }
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        case WM_LBUTTONUP: {
            int k = ButtonAt(*s, POINT{ (short)LOWORD(lp), (short)HIWORD(lp) });
            const int was = s->pressed;
            s->pressed = -1;
            ReleaseCapture();
            InvalidateRect(h, nullptr, FALSE);
            if (k >= 0 && k == was) Finish(h, *s, s->buttons[(size_t)k].id);
            return 0;
        }
        case WM_KEYDOWN: {
            const int n = (int)s->buttons.size();
            if (wp == VK_ESCAPE) { Finish(h, *s, s->cancelId); return 0; }
            if (wp == VK_RETURN || wp == VK_SPACE) { if (n) Finish(h, *s, s->buttons[(size_t)s->focus].id); return 0; }
            if (n && (wp == VK_TAB || wp == VK_RIGHT || wp == VK_LEFT)) {
                const bool back = wp == VK_LEFT || (wp == VK_TAB && GetKeyState(VK_SHIFT) < 0);
                s->focus = (s->focus + (back ? n - 1 : 1)) % n;
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        }
        case WM_GETDLGCODE: return DLGC_WANTALLKEYS;
        case WM_CLOSE: Finish(h, *s, s->cancelId); return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

}  // namespace

namespace ui {

int Ask(HWND owner, const std::wstring& title, const std::wstring& heading, const std::wstring& text,
        const std::vector<Button>& buttons, int defaultId, int cancelId, Icon icon) {
    static bool registered = false;
    HINSTANCE inst = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSEXW wc{ sizeof(wc) };
        wc.lpfnWndProc = WndProc;
        wc.hInstance = inst;
        wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        wc.lpszClassName = kClass;
        RegisterClassExW(&wc);
        registered = true;
    }
    State s;
    s.heading = heading;
    s.text = text;
    s.buttons = buttons;
    s.icon = icon;
    s.cancelId = cancelId;
    s.result = cancelId;
    for (size_t i = 0; i < buttons.size(); i++)
        if (buttons[i].id == defaultId) s.focus = (int)i;

    // Centred on the owner when it is on screen, else on the monitor with the mouse.
    const bool ownerShown = owner && IsWindowVisible(owner);
    POINT at{};
    RECT ownerRect{};
    if (ownerShown && GetWindowRect(owner, &ownerRect)) at = { (ownerRect.left + ownerRect.right) / 2, (ownerRect.top + ownerRect.bottom) / 2 };
    else GetCursorPos(&at);
    s.dpi = DpiAt(at);
    const wchar_t* family = theme::Family(text + heading);
    s.body = MakeFont(s.dpi, 13, FW_NORMAL, family);
    s.bold = MakeFont(s.dpi, 15, FW_SEMIBOLD, family);
    s.glyphs = MakeFont(s.dpi, 26, FW_NORMAL, L"Segoe Fluent Icons");
    SIZE client = Layout(s);

    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU, exStyle = WS_EX_DLGMODALFRAME | (ownerShown ? 0 : WS_EX_TOPMOST);
    RECT wr{ 0, 0, client.cx, client.cy };
    AdjustWindowRectExForDpi(&wr, style, FALSE, exStyle, s.dpi);
    const int w = wr.right - wr.left, hgt = wr.bottom - wr.top;
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(MonitorFromPoint(at, MONITOR_DEFAULTTOPRIMARY), &mi);
    int x = at.x - w / 2, y = at.y - hgt / 2;
    x = std::clamp(x, (int)mi.rcWork.left, std::max((int)mi.rcWork.left, (int)mi.rcWork.right - w));
    y = std::clamp(y, (int)mi.rcWork.top, std::max((int)mi.rcWork.top, (int)mi.rcWork.bottom - hgt));
    HWND h = CreateWindowExW(exStyle | (i18n::Rtl() ? WS_EX_LAYOUTRTL : 0), kClass, title.c_str(), style, x, y, w, hgt,
                             ownerShown ? owner : nullptr, nullptr, inst, &s);
    if (!h) {
        DeleteObject(s.body);
        DeleteObject(s.bold);
        DeleteObject(s.glyphs);
        return cancelId;
    }
    // Dark title bar (Windows 10 2004+) in the panel's surface colour (Windows 11).
    BOOL dark = TRUE;
    DwmSetWindowAttribute(h, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
    COLORREF caption = kSurface, captionText = kOnSurface, border = kOutline;
    DwmSetWindowAttribute(h, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof(caption));
    DwmSetWindowAttribute(h, 36 /* DWMWA_TEXT_COLOR */, &captionText, sizeof(captionText));
    DwmSetWindowAttribute(h, 34 /* DWMWA_BORDER_COLOR */, &border, sizeof(border));
    MessageBeep(icon == Icon::Warning ? MB_ICONWARNING : icon == Icon::Question ? MB_ICONQUESTION : MB_ICONINFORMATION);

    const bool ownerEnabled = ownerShown && IsWindowEnabled(owner);
    if (ownerEnabled) EnableWindow(owner, FALSE);
    ShowWindow(h, SW_SHOW);
    SetForegroundWindow(h);
    SetFocus(h);
    MSG m;
    bool quit = false;
    while (!s.done) {
        if (GetMessageW(&m, nullptr, 0, 0) <= 0) { quit = true; break; }
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if (ownerEnabled) {
        EnableWindow(owner, TRUE);
        SetForegroundWindow(owner);
    }
    if (IsWindow(h)) DestroyWindow(h);
    DeleteObject(s.body);
    DeleteObject(s.bold);
    DeleteObject(s.glyphs);
    if (quit) PostQuitMessage((int)m.wParam);
    return s.result;
}

int Message(HWND owner, const std::wstring& text, const std::wstring& title, UINT flags) {
    std::vector<Button> b;
    int cancel = IDCANCEL;
    switch (flags & MB_TYPEMASK) {
        case MB_OKCANCEL: b = { { T(L"OK"), IDOK }, { T(L"Cancel"), IDCANCEL } }; break;
        case MB_YESNO: b = { { T(L"Yes"), IDYES }, { T(L"No"), IDNO } }; cancel = IDNO; break;
        case MB_YESNOCANCEL: b = { { T(L"Yes"), IDYES }, { T(L"No"), IDNO }, { T(L"Cancel"), IDCANCEL } }; break;
        default: b = { { T(L"OK"), IDOK } }; cancel = IDOK; break;
    }
    const UINT def = (flags & MB_DEFMASK) == MB_DEFBUTTON3 ? 2 : (flags & MB_DEFMASK) == MB_DEFBUTTON2 ? 1 : 0;
    const int defaultId = b[std::min<size_t>(def, b.size() - 1)].id;
    const UINT iconFlag = flags & MB_ICONMASK;
    Icon icon = iconFlag == MB_ICONQUESTION ? Icon::Question
              : iconFlag == MB_ICONWARNING || iconFlag == MB_ICONERROR ? Icon::Warning
              : iconFlag == MB_ICONINFORMATION ? Icon::Info : Icon::None;
    return Ask(owner, title, L"", text, b, defaultId, cancel, icon);
}

}  // namespace ui
