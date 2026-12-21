#pragma once

#include <windows.h>

namespace etab {

class WinEHook {
public:
    WinEHook() = default;
    ~WinEHook();

    WinEHook(const WinEHook&) = delete;
    WinEHook& operator=(const WinEHook&) = delete;

    bool Install(HWND targetHwnd, UINT notifyMsg);
    void Uninstall();
    bool IsInstalled() const noexcept { return m_hook != nullptr; }

private:
    static LRESULT CALLBACK KeyboardProc(int nCode, WPARAM wParam, LPARAM lParam);
    static WinEHook* s_instance;

    HHOOK m_hook = nullptr;
    HWND m_targetHwnd = nullptr;
    UINT m_notifyMsg = 0;
    bool m_swallowNextEKeyUp = false;
};

}  // namespace etab
