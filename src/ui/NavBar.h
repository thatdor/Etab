#pragma once

#include <windows.h>
#include <wil/resource.h>

#include <array>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace etab {

struct BreadcrumbSegment {
    std::wstring label;
    std::wstring targetPath;
    RECT rect{};
};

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

    void SetPath(std::wstring_view path, std::wstring_view displayTitle = {});
    void SetBookmarked(bool bookmarked);
    void FocusAddressBar();
    bool HandleEditKey(const MSG& msg);

    bool IsEditMode() const noexcept { return m_editMode; }
    const std::vector<BreadcrumbSegment>& Segments() const noexcept { return m_segments; }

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
    void RebuildBreadcrumbs();
    void LayoutBreadcrumbs();
    void EnterEditMode();
    void ExitEditMode(bool restoreText);
    void ShowOverflowBreadcrumbsMenu();
    int HitTestButton(POINT pt) const noexcept;
    int HitTestSegment(POINT pt) const noexcept;
    void Paint(HDC hdc);
    std::wstring ReadEditText() const;

    static void EnsureClassRegistered(HINSTANCE hInst);
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK EditSubclassProc(
        HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR uIdSubclass, DWORD_PTR dwRefData);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    HWND m_editHwnd = nullptr;
    UINT m_dpi = 96;
    wil::unique_hfont m_font;
    wil::unique_hbrush m_editBrush;
    NavBarCallbacks m_callbacks;

    std::wstring m_currentPath;
    std::wstring m_displayTitle;
    bool m_bookmarked = false;
    bool m_editMode = false;

    std::vector<BreadcrumbSegment> m_segments;
    size_t m_firstVisibleSegment = 0;
    bool m_hasOverflowSegments = false;
    RECT m_overflowSegRect{};
    std::vector<RECT> m_sepRects;

    std::array<RECT, static_cast<size_t>(ButtonId::Count)> m_buttonRects{};
    RECT m_addressBoxRect{};
    int m_hoverButton = -1;
    int m_hoverSegment = -1;
    bool m_hoverOverflowSeg = false;
    bool m_trackingMouse = false;
};

}  // namespace etab
