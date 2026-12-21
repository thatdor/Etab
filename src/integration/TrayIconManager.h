#pragma once

#include <windows.h>
#include <wil/resource.h>

#include <functional>

namespace etab {

struct TrayIconCallbacks {
    std::function<void()> onShowWindow;
    std::function<void()> onNewTab;
    std::function<void()> onOpenSettings;
    std::function<void()> onExit;
};

class TrayIconManager {
public:
    TrayIconManager() = default;
    ~TrayIconManager();

    TrayIconManager(const TrayIconManager&) = delete;
    TrayIconManager& operator=(const TrayIconManager&) = delete;

    bool Show(HWND ownerHwnd, UINT callbackMsg, TrayIconCallbacks callbacks);
    void Hide();
    bool ReRegister();
    void UpdateDpi(UINT dpi);
    bool IsVisible() const noexcept { return m_visible; }

    void HandleTrayMessage(LPARAM lParam);

private:
    void ShowContextMenu();

    HWND m_ownerHwnd = nullptr;
    UINT m_callbackMsg = 0;
    bool m_visible = false;
    wil::unique_hicon m_icon;
    TrayIconCallbacks m_callbacks;
};

}  // namespace etab
