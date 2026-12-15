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
    if (msg.hwnd != mainHwnd && !IsChild(mainHwnd, msg.hwnd)) {
        return false;
    }

    const HWND focusHwnd = GetFocus();
    const HWND addressEdit = host.GetAddressEditHwnd();

    // 1. Address bar Edit control gets standard editing keys, plus Enter/Esc hooks.
    if (focusHwnd && focusHwnd == addressEdit) {
        if (host.HandleAddressEditKey(msg)) {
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

    // 4. Forward remaining keys to active ExplorerBrowser IShellView::TranslateAccelerator.
    if (host.TranslateActiveViewAccelerator(msg)) {
        return true;
    }

    return false;
}

}  // namespace etab
