#include "integration/WinEHook.h"

namespace etab {

WinEHook* WinEHook::s_instance = nullptr;

WinEHook::~WinEHook() {
    Uninstall();
}

bool WinEHook::Install(HWND targetHwnd, UINT notifyMsg) {
    Uninstall();
    if (!targetHwnd || !IsWindow(targetHwnd) || notifyMsg == 0) {
        return false;
    }
    m_targetHwnd = targetHwnd;
    m_notifyMsg = notifyMsg;
    m_swallowNextEKeyUp = false;
    s_instance = this;
    m_hook = SetWindowsHookExW(WH_KEYBOARD_LL, &WinEHook::KeyboardProc, GetModuleHandleW(nullptr), 0);
    if (!m_hook) {
        s_instance = nullptr;
        m_targetHwnd = nullptr;
        m_notifyMsg = 0;
        return false;
    }
    return true;
}

void WinEHook::Uninstall() {
    if (m_hook) {
        UnhookWindowsHookEx(m_hook);
        m_hook = nullptr;
    }
    m_targetHwnd = nullptr;
    m_notifyMsg = 0;
    m_swallowNextEKeyUp = false;
    if (s_instance == this) {
        s_instance = nullptr;
    }
}

LRESULT CALLBACK WinEHook::KeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION && s_instance && lParam) {
        const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        if ((kb->flags & LLKHF_INJECTED) != 0) {
            return CallNextHookEx(s_instance->m_hook, nCode, wParam, lParam);
        }
        if ((wParam == WM_KEYUP || wParam == WM_SYSKEYUP) && kb->vkCode == 'E') {
            if (s_instance->m_swallowNextEKeyUp) {
                s_instance->m_swallowNextEKeyUp = false;
                return 1;
            }
        } else if ((wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN) && kb->vkCode == 'E') {
            const bool winDown = ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) ||
                                 ((GetAsyncKeyState(VK_RWIN) & 0x8000) != 0);
            const bool ctrlDown = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool altDown = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
            const bool shiftDown = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;

            if (winDown && !ctrlDown && !altDown && !shiftDown) {
                HWND target = s_instance->m_targetHwnd;
                UINT msg = s_instance->m_notifyMsg;
                if (target && IsWindow(target)) {
                    s_instance->m_swallowNextEKeyUp = true;
                    // Emit a benign VK_NONAME key-up so Windows suppresses the Start Menu on Win release.
                    INPUT inp{};
                    inp.type = INPUT_KEYBOARD;
                    inp.ki.wVk = 0xFF;
                    inp.ki.dwFlags = KEYEVENTF_KEYUP;
                    SendInput(1, &inp, sizeof(inp));
                    PostMessageW(target, msg, 0, 0);
                    return 1;
                }
            }
        }
    }
    return CallNextHookEx(s_instance ? s_instance->m_hook : nullptr, nCode, wParam, lParam);
}

}  // namespace etab
