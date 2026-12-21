#pragma once

#include "ui/AddressAutocomplete.h"
#include "ui/Theme.h"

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
    std::function<void(POINT screenPt)> onShowRecentLocations;
    std::function<void()> onUp;
    std::function<void()> onRefresh;
    std::function<void()> onNewFolder;
    std::function<void()> onToggleSplitView;
    std::function<void()> onToggleFolderSizes;
    std::function<void()> onToggleBookmark;
    std::function<void(POINT screenPt)> onOpenMenu;
    std::function<void(std::wstring_view path)> onNavigatePath;
    std::function<void(std::wstring_view path)> onOpenPathBackground;
    std::function<void()> onBackBackground;
    std::function<void()> onForwardBackground;
    std::function<void()> onUpBackground;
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
    void SetSplitViewActive(bool active);
    void SetFolderSizesActive(bool active);
    void SetNavigationState(bool canBack, bool canForward, bool hasRecent, bool canCreateFolder);
    void FocusAddressBar();
    bool HandleEditKey(const MSG& msg);
    void DismissAutocomplete();
    void ClearAutocompleteCache() { m_autocomplete.ClearCache(); }
    void RepositionAutocomplete();

    bool IsEditMode() const noexcept { return m_editMode; }
    bool IsAutocompleteOpen() const noexcept { return m_autocomplete.IsOpen(); }
    const std::vector<AddressSuggestion>& AutocompleteItems() const noexcept { return m_autocomplete.Items(); }
    int AutocompleteSelectedIndex() const noexcept { return m_autocomplete.SelectedIndex(); }
    std::wstring CurrentEditText() const { return ReadEditText(); }
    void SimulateEditInputForTest(std::wstring_view text, bool suppressInline = false);
    const std::vector<BreadcrumbSegment>& Segments() const noexcept { return m_segments; }

    HWND Hwnd() const noexcept { return m_hwnd; }
    HWND AddressEditHwnd() const noexcept { return m_editHwnd; }
    void ReleaseBackBuffer() noexcept {
        m_backBuffer.Reset();
        m_autocomplete.ReleaseMemory();
    }

private:
    enum class ButtonId : int {
        Back = 0,
        Forward = 1,
        Recent = 2,
        Up = 3,
        Refresh = 4,
        NewFolder = 5,
        FolderSizes = 6,
        SplitView = 7,
        Star = 8,
        Menu = 9,
        Count = 10
    };

    struct BreadcrumbSep {
        RECT rect{};
        size_t parentSegmentIndex = 0;
    };

    int Scale(int dip) const noexcept;
    void RebuildFont();
    void LayoutControls();
    void RebuildBreadcrumbs();
    void LayoutBreadcrumbs();
    void EnterEditMode();
    void ExitEditMode(bool restoreText);
    void ShowOverflowBreadcrumbsMenu();
    void ShowSubfoldersMenu(size_t sepIndex);
    bool IsButtonEnabled(ButtonId id) const noexcept;
    void UpdateTooltip(int hoverBtn);
    int HitTestButton(POINT pt) const noexcept;
    int HitTestSegment(POINT pt) const noexcept;
    int HitTestSeparator(POINT pt) const noexcept;
    void Paint(HDC hdc);
    std::wstring ReadEditText() const;
    void SetEditTextProgrammatic(std::wstring_view text, int selStart, int selEnd);
    RECT AddressBoxScreenRect() const noexcept;
    void UpdateAutocompleteFromEdit(bool allowInlinePreview);
    void CommitAutocompleteSuggestion(const AddressSuggestion& suggestion);
    void ApplyAutocompleteSelectionToEdit(int idx);

    static void EnsureClassRegistered(HINSTANCE hInst);
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK EditSubclassProc(
        HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR uIdSubclass, DWORD_PTR dwRefData);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    HWND m_editHwnd = nullptr;
    HWND m_tooltipHwnd = nullptr;
    UINT m_dpi = 96;
    wil::unique_hfont m_font;
    wil::unique_hfont m_iconFont;
    wil::unique_hfont m_smallIconFont;
    wil::unique_hbrush m_editBrush;
    NavBarCallbacks m_callbacks;

    std::wstring m_currentPath;
    std::wstring m_displayTitle;
    std::wstring m_lastTooltipText;
    bool m_bookmarked = false;
    bool m_splitViewActive = false;
    bool m_folderSizesActive = false;
    bool m_editMode = false;
    bool m_canBack = false;
    bool m_canForward = false;
    bool m_hasRecent = false;
    bool m_canCreateFolder = false;

    std::vector<BreadcrumbSegment> m_segments;
    size_t m_firstVisibleSegment = 0;
    bool m_hasOverflowSegments = false;
    RECT m_overflowSegRect{};
    std::vector<BreadcrumbSep> m_seps;

    std::array<RECT, static_cast<size_t>(ButtonId::Count)> m_buttonRects{};
    int m_dividerX = -1;
    RECT m_addressBoxRect{};
    int m_hoverButton = -1;
    int m_hoverSegment = -1;
    int m_hoverSep = -1;
    bool m_hoverOverflowSeg = false;
    bool m_trackingMouse = false;
    GdiBackBuffer m_backBuffer;

    AddressAutocompletePopup m_autocomplete;
    std::wstring m_userTypedText;
    bool m_updatingEditText = false;
    bool m_suppressInlineAppend = false;
    bool m_hasInlinePreview = false;
    bool m_inImeComposition = false;
};

}  // namespace etab
