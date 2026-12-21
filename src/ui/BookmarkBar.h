#pragma once

#include "app/AppConfig.h"
#include "app/BookmarkModel.h"
#include "shell/IconCache.h"
#include "ui/BookmarkPopupMenu.h"
#include "ui/Theme.h"

#include <windows.h>
#include <oleidl.h>
#include <shellapi.h>
#include <wil/com.h>
#include <wil/resource.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace etab {

struct BookmarkBarCallbacks {
    std::function<void(const std::wstring& path)> onOpenCurrentTab;
    std::function<void(const std::wstring& path)> onOpenNewTabBackground;
    std::function<std::pair<std::wstring, std::wstring>()> getCurrentFolderInfo;
    std::function<void()> onHideBookmarkBar;
    std::function<void()> onBookmarksChanged;
    std::function<void(const std::wstring& targetDir, const std::vector<std::wstring>& files, bool move)>
        onDropFilesOnBookmark;
};

class BookmarkBar {
public:
    BookmarkBar();
    ~BookmarkBar();

    BookmarkBar(const BookmarkBar&) = delete;
    BookmarkBar& operator=(const BookmarkBar&) = delete;

    bool Create(HWND parentHwnd,
                UINT dpi,
                BookmarkModel* model,
                IconCache* iconCache,
                BookmarkMenuController* menuController,
                int maxButtonWidthDip,
                BookmarkClipMode clipMode,
                bool closeMenuOnMiddleClick,
                BookmarkBarCallbacks callbacks);
    void Destroy();

    void SetBounds(int x, int y, int width, int height);
    void SetVisible(bool visible);
    void SetDpi(UINT dpi);
    void SetMaxButtonWidthDip(int dip);
    void SetClipMode(BookmarkClipMode mode);
    void SetFolderIconStyle(BookmarkFolderIconStyle style);
    void SetCloseMenuOnMiddleClick(bool closeOnMiddle);
    int PreferredHeight() const noexcept;
    void Refresh();

    void UpdateExternalDropFeedback(POINT screenPt);
    bool CommitExternalBookmarkDrop(const std::wstring& title, const std::wstring& path, POINT screenPt);
    void ClearExternalDropFeedback();

    std::optional<RECT> ItemRectForRootIndex(size_t rootIndex) const noexcept;
    HWND Hwnd() const noexcept { return m_hwnd; }
    void ReleaseBackBuffer() noexcept { m_backBuffer.Reset(); }

private:
    class DropTarget;
    friend class DropTarget;

    struct ButtonLayout {
        size_t rootIndex = 0;
        RECT rect{};
    };

    enum class HitKind {
        None,
        Item,
        Overflow,
    };

    struct HitResult {
        HitKind kind = HitKind::None;
        size_t rootIndex = 0;
    };

    int Scale(int dip) const noexcept;
    void RebuildFont();
    void RecomputeLayouts();
    HitResult HitTest(POINT pt) const noexcept;
    RECT RectForHit(const HitResult& hit) const noexcept;
    void Paint(HDC hdc);
    void UpdateTooltip(const HitResult& hit);

    void ShowFolderPopup(size_t rootIndex);
    void ShowOverflowPopup();
    BookmarkPopupCallbacks MakePopupCallbacks(const std::string& contextFolderId);
    void ShowNodeContextMenu(const std::string& nodeId, const std::string& parentFolderId, POINT screenPt);
    void OnBookmarkMutated();

    // Drag & drop helpers
    std::string FindFileDropBookmarkTarget(POINT screenPt, bool requireCenter) const;
    void UpdateFileTransferFeedback(const std::string& targetBookmarkId);
    void UpdateDropFeedback(POINT screenPt, const std::string& dragNodeId = {});
    void ClearDropFeedback();
    bool HandleDropFiles(HDROP hDrop, POINT screenPt);

    static void EnsureClassRegistered(HINSTANCE hInst);
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    HWND m_tooltipHwnd = nullptr;
    UINT m_dpi = 96;
    wil::unique_hfont m_font;
    wil::unique_hfont m_iconFont;

    BookmarkModel* m_model = nullptr;
    IconCache* m_iconCache = nullptr;
    BookmarkMenuController* m_menuController = nullptr;
    int m_maxButtonWidthDip = 140;
    BookmarkClipMode m_clipMode = BookmarkClipMode::Left;
    BookmarkFolderIconStyle m_folderIconStyle = BookmarkFolderIconStyle::NativeOpenFolder;
    bool m_closeMenuOnMiddleClick = false;
    BookmarkBarCallbacks m_callbacks;

    std::vector<ButtonLayout> m_layouts;
    size_t m_visibleCount = 0;
    RECT m_overflowRect{};
    bool m_hasOverflow = false;

    HitResult m_hover{};
    std::wstring m_lastTooltipText;
    bool m_trackingMouse = false;

    // Drag-drop state
    DropTarget* m_dropTarget = nullptr;
    bool m_dragOverActive = false;
    int m_dropInsertX = -1;
    int m_dropInsertIndex = -1;
    std::string m_dropTargetFolderId;
    std::string m_dropTargetBookmarkId;

    // Internal bookmark drag state
    bool m_mouseDownItem = false;
    bool m_draggingBookmark = false;
    size_t m_pressRootIndex = 0;
    std::string m_dragNodeId;
    POINT m_dragStartPt{};
    GdiBackBuffer m_backBuffer;
};

}  // namespace etab
