#pragma once

#include <windows.h>
#include <wil/resource.h>

#include <array>
#include <functional>
#include <string>
#include <string_view>

namespace etab {

struct NavBarCallbacks {
    std::function<void()> onBack;
    std::function<void()> onForward;
    std::function<void()> onUp;
    std::function<void()> onRefresh;
    std::function<void()> onToggleBookmark;
    std::function<void(POINT screenPt)> onOpenMenu;
    std::function<void(std::wstring_view path)> onNavigatePath;
    std::function<void()> onEscapeAddressBar;
};

class NavBar {
public:
    NavBar() = default;
    ~NavBar();

    NavBar(const NavBar&) = delete;
    NavBar& operator=(const NavBar&) = delete;

    bool Create(HWND parentHwnd, UINT dpi, NavBarCallbacks callbacks);
    void SetBounds(int x, int y, int width, int height);
    void SetDpi(UINT dpi);
    int PreferredHeight() const noexcept;

    void SetPath(std::wstring_view path);
    void SetBookmarked(bool bookmarked);
    void FocusAddressBar();
    bool HandleEditKey(const MSG& msg);

    HWND Hwnd() const noexcept { return m_hwnd; }
    HWND AddressEditHwnd() const noexcept { return m_editHwnd; }

private:
    enum class ButtonId : int {
        Back = 0,
        Forward = 1,
        Up = 2,
        Refresh = 3,
        Star = 4,
        Menu = 5,
        Count = 6
    };

    int Scale(int dip) const noexcept;
    void RebuildFont();
    void LayoutControls();
    int HitTestButton(POINT pt) const noexcept;
    void Paint(HDC hdc);
    std::wstring ReadEditText() const;

    static void EnsureClassRegistered(HINSTANCE hInst);
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    HWND m_editHwnd = nullptr;
    UINT m_dpi = 96;
    wil::unique_hfont m_font;
    wil::unique_hbrush m_editBrush;
    NavBarCallbacks m_callbacks;

    std::wstring m_currentPath;
    bool m_bookmarked = false;
    std::array<RECT, static_cast<size_t>(ButtonId::Count)> m_buttonRects{};
    RECT m_addressBoxRect{};
    int m_hoverButton = -1;
    bool m_trackingMouse = false;
};

}  // namespace etab
