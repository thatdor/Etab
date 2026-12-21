#pragma once

#include "search/PinyinIndex.h"
#include "ui/Theme.h"

#include <windows.h>
#include <wil/resource.h>

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace etab {

struct PaletteItem {
    std::wstring id;
    std::wstring title;
    std::wstring subtitle;
    std::wstring shortcut;
    std::wstring category;
    std::wstring keywords;
    bool isCommand = false;
    std::function<void()> action;
};

class CommandPaletteOverlay {
public:
    CommandPaletteOverlay() = default;
    ~CommandPaletteOverlay();

    CommandPaletteOverlay(const CommandPaletteOverlay&) = delete;
    CommandPaletteOverlay& operator=(const CommandPaletteOverlay&) = delete;

    bool Show(HWND ownerHwnd,
              const RECT& mainWindowScreenRect,
              UINT dpi,
              bool commandMode,
              std::vector<PaletteItem> jumpItems,
              std::vector<PaletteItem> commandItems,
              std::function<void(bool restoreFocus)> onDismissed);
    void Hide(bool restoreFocus = false);
    void ReleaseBackBuffer() noexcept { m_backBuffer.Reset(); }
    void Reposition(const RECT& mainWindowScreenRect, UINT dpi);

    bool IsOpen() const noexcept;
    HWND Hwnd() const noexcept { return m_hwnd; }
    HWND EditHwnd() const noexcept { return m_editHwnd; }

    bool HandleKeyMessage(const MSG& msg);

    // Test helpers
    void SetQueryForTest(const std::wstring& query);
    size_t MatchCount() const noexcept { return m_matches.size(); }
    std::wstring SelectedTitle() const;

private:
    struct IndexedEntry {
        PaletteItem item;
        std::wstring titleLower;
        std::wstring subtitleLower;
        std::wstring keywordsLower;
        PinyinText titlePinyin;
        PinyinText subtitlePinyin;
    };

    struct MatchEntry {
        size_t entryIdx = 0;
        int score = 0;
        std::vector<std::pair<size_t, size_t>> highlightRanges;
    };

    int Scale(int dip) const noexcept;
    void RebuildFonts();
    void Refilter();
    void UpdateWindowGeometry();
    void MoveSelection(int delta);
    void TriggerSelected();
    int HitTestRow(POINT clientPt) const noexcept;
    void Paint(HDC hdc);

    static void EnsureClassRegistered(HINSTANCE hInst);
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_ownerHwnd = nullptr;
    HWND m_hwnd = nullptr;
    HWND m_editHwnd = nullptr;
    UINT m_dpi = 96;
    RECT m_anchorScreenRect{};

    wil::unique_hfont m_font;
    wil::unique_hfont m_boldFont;
    wil::unique_hfont m_subFont;
    wil::unique_hfont m_iconFont;
    wil::unique_hbrush m_editBgBrush;

    bool m_startInCommandMode = false;
    bool m_activeCommandMode = false;
    std::vector<IndexedEntry> m_jumpEntries;
    std::vector<IndexedEntry> m_cmdEntries;
    std::vector<MatchEntry> m_matches;
    std::wstring m_query;
    size_t m_selectedIndex = 0;
    size_t m_scrollOffset = 0;
    int m_wheelRemainder = 0;
    int m_hoverRow = -1;

    bool m_suppressDeactivate = false;
    bool m_updatingEdit = false;
    bool m_trackingMouse = false;
    GdiBackBuffer m_backBuffer;
    std::function<void(bool)> m_onDismissed;
};

}  // namespace etab
