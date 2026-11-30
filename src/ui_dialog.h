#pragma once
// Message boxes in the panel's look (dark surface, Segoe UI, the panel's button colours and a dark title
// bar), like F1DockTimers' dialogs, instead of the light Windows ones. Modal to `owner` (may be null or
// hidden: then it is centred on the monitor with the mouse and comes to the front).
#include <windows.h>

#include <string>
#include <vector>

namespace ui {

enum class Icon { None, Info, Question, Warning };

struct Button {
    std::wstring label;
    int id = 0;
};

// Shows `text` (and a bold `heading` above it when not empty) with `buttons` left to right. Returns the id
// of the clicked button; `cancelId` for Esc, Alt+F4 or the title bar's close button. Enter picks the
// focused button, which starts as `defaultId`.
int Ask(HWND owner, const std::wstring& title, const std::wstring& heading, const std::wstring& text,
        const std::vector<Button>& buttons, int defaultId, int cancelId, Icon icon = Icon::Question);

// Drop-in for MessageBoxW with MB_OK, MB_OKCANCEL, MB_YESNO or MB_YESNOCANCEL, the MB_ICON* flags and
// MB_DEFBUTTON2 / 3. Returns IDOK, IDCANCEL, IDYES or IDNO like MessageBoxW.
int Message(HWND owner, const std::wstring& text, const std::wstring& title, UINT flags);

}  // namespace ui
