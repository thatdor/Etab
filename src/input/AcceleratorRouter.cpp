#include "input/AcceleratorRouter.h"

#include <iterator>

namespace etab {
namespace {

bool IsEditClassWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) {
        return false;
    }
    wchar_t cls[32]{};
    if (GetClassNameW(hwnd, cls, static_cast<int>(std::size(cls))) == 0) {
        return false;
    }
    return _wcsicmp(cls, L"Edit") == 0;
}

}  // namespace

bool AcceleratorRouter::ProcessMessage(IAcceleratorHost& host, MSG& msg) {
    if (msg.message < WM_KEYFIRST || msg.message > WM_KEYLAST) {
        return false;
    }

    const HWND mainHwnd = host.GetMainHwnd();
    if (!mainHwnd) {
        return false;
    }
    const HWND quickSearchHwnd = host.GetQuickSearchHwnd();
    const HWND paletteHwnd = host.GetCommandPaletteHwnd();
    const bool inMain = (msg.hwnd == mainHwnd || IsChild(mainHwnd, msg.hwnd));
    const bool inQuickSearch = quickSearchHwnd &&
                               (msg.hwnd == quickSearchHwnd || IsChild(quickSearchHwnd, msg.hwnd));
    const bool inPalette = paletteHwnd &&
                           (msg.hwnd == paletteHwnd || IsChild(paletteHwnd, msg.hwnd));
    if (!inMain && !inQuickSearch && !inPalette) {
        return false;
    }

    const HWND focusHwnd = GetFocus();
    const HWND addressEdit = host.GetAddressEditHwnd();
    const HWND quickSearchEdit = host.GetQuickSearchEditHwnd();
    const HWND paletteEdit = host.GetCommandPaletteEditHwnd();

    // 1. Address bar Edit control gets standard editing keys, plus Enter/Esc hooks.
    if (focusHwnd && focusHwnd == addressEdit) {
        if (host.HandleAddressEditKey(msg)) {
            return true;
        }
        return false;
    }

    // 1b. QuickSearch overlay Edit control handles navigation/Enter/Esc/Ctrl+Shift+C.
    if (focusHwnd && quickSearchEdit && focusHwnd == quickSearchEdit) {
        if (host.HandleQuickSearchKey(msg)) {
            return true;
        }
        return false;
    }

    // 1c. Command Palette Edit control handles navigation/Enter/Esc.
    if (focusHwnd && paletteEdit && focusHwnd == paletteEdit) {
        if (host.HandleCommandPaletteKey(msg)) {
            return true;
        }
        return false;
    }

    // 2. Inline rename Edit inside DefView or NavPane must not have Delete/Enter/Esc stolen.
    if (IsEditClassWindow(focusHwnd)) {
        return false;
    }

    // 3. Application-level tab and navigation shortcuts.
    if (msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) {
        if (host.HandleAppShortcut(msg)) {
            return true;
        }
    }

    // 3b. Direct find-as-you-type activation when file view is focused.
    if (msg.message == WM_KEYDOWN) {
        if (host.TryBeginQuickSearchFromKey(msg)) {
            return true;
        }
    }

    // 4. Forward remaining keys to active ExplorerBrowser IShellView::TranslateAccelerator.
    if (host.TranslateActiveViewAccelerator(msg)) {
        return true;
    }

    return false;
}

}  // namespace etab
