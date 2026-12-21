#pragma once

#include "ui/Theme.h"

#include <windows.h>
#include <wil/resource.h>

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace etab {

struct AddressSuggestion {
    std::wstring displayText;
    std::wstring navigatePath;
    size_t parentPrefixLen = 0;
    size_t matchOffset = 0;
    size_t matchLength = 0;
    bool isPrefixMatch = false;
    bool isDrive = false;
};

class AddressAutocompletePopup {
public:
    AddressAutocompletePopup() = default;
    ~AddressAutocompletePopup();

    AddressAutocompletePopup(const AddressAutocompletePopup&) = delete;
    AddressAutocompletePopup& operator=(const AddressAutocompletePopup&) = delete;

    static wchar_t PreferredSlashForText(std::wstring_view text) noexcept;

    std::vector<AddressSuggestion> QuerySuggestions(std::wstring_view input);

    void Show(HWND ownerHwnd,
              const RECT& anchorScreenRect,
              UINT dpi,
              std::vector<AddressSuggestion> items,
              int selectedIndex,
              std::function<void(const AddressSuggestion&)> onCommit);
    void Reposition(const RECT& anchorScreenRect, UINT dpi);
    void Hide();
    void ClearCache();
    void ReleaseMemory();
    void SetSelectedIndex(int idx);

    bool IsOpen() const noexcept;
    const std::vector<AddressSuggestion>& Items() const noexcept { return m_items; }
    int SelectedIndex() const noexcept { return m_selectedIndex; }
    int ScrollOffset() const noexcept { return m_scrollOffset; }
    HWND Hwnd() const noexcept { return m_hwnd; }

private:
    struct CachedDirEntry {
        std::wstring name;
        std::wstring nameLower;
        std::wstring namePinyinInitials;
        bool hidden = false;
    };

    int Scale(int dip) const noexcept;
    void RebuildFonts();
    void UpdateGeometry();
    void EnsureVisible(int idx);
    int HitTestRow(POINT clientPt) const noexcept;
    RECT RowRect(int visibleRow) const noexcept;
    void Paint(HDC hdc);
    const std::vector<CachedDirEntry>& GetDirectoryEntries(const std::wstring& fsParent);

    static void EnsureClassRegistered(HINSTANCE hInst);
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    HWND m_ownerHwnd = nullptr;
    UINT m_dpi = 96;
    wil::unique_hfont m_font;
    wil::unique_hfont m_boldFont;
    wil::unique_hfont m_iconFont;
    GdiBackBuffer m_backBuffer;

    RECT m_anchorScreenRect{};
    int m_width = 240;
    int m_height = 40;
    int m_rowHeight = 26;
    int m_scrollOffset = 0;
    int m_wheelRemainder = 0;
    int m_selectedIndex = -1;
    int m_hoverIndex = -1;
    bool m_trackingMouse = false;

    std::vector<AddressSuggestion> m_items;
    std::function<void(const AddressSuggestion&)> m_onCommit;

    std::wstring m_cachedDirKey;
    ULONGLONG m_cachedDirTick = 0;
    bool m_cachedDirTruncated = false;
    std::vector<CachedDirEntry> m_cachedEntries;
};

}  // namespace etab
