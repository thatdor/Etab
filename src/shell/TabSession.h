#pragma once

#include "shell/ExplorerSite.h"
#include "shell/IconCache.h"
#include "shell/PidlUtils.h"

#include <windows.h>
#include <shobjidl.h>
#include <wil/com.h>
#include <wil/resource.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace etab {

struct TabHistoryItem {
    UniquePidl pidl;
    std::wstring title;
    std::wstring path;
};

struct ViewItemEntry {
    std::wstring displayName;
    std::wstring parsingName;
    std::wstring fullPath;
    UniquePidl absolutePidl;
    bool isFolder = false;
};

class TabSession final : public IExplorerSiteHost {
public:
    using StateChangedCallback = std::function<void(TabSession&)>;
    using NavigationPendingCallback = std::function<bool(TabSession&, PCIDLIST_ABSOLUTE)>;

    TabSession(uint64_t id,
               PCIDLIST_ABSOLUTE initialPidl,
               bool showStatusBar,
               StateChangedCallback onStateChanged,
               PaneVisibilityConfig paneVis = {},
               IconCache* iconCache = nullptr,
               HWND iconNotifyHwnd = nullptr,
               UINT iconNotifyMsg = 0);
    ~TabSession() override;

    TabSession(const TabSession&) = delete;
    TabSession& operator=(const TabSession&) = delete;

    void SetNavigationPendingCallback(NavigationPendingCallback cb) { m_onNavigationPending = std::move(cb); }

    bool EnsureInitialized(HWND parentHwnd, const RECT& bounds);
    void Hibernate();
    void Destroy();
    void ApplyPaneVisibility(const PaneVisibilityConfig& vis, HWND parentHwnd, const RECT& bounds);

    void SetBounds(const RECT& bounds);
    void SetVisible(bool visible);

    bool NavigateToPidl(PCIDLIST_ABSOLUTE pidl);
    bool NavigateToPath(std::wstring_view path);
    bool NavigateAndSelectFile(std::wstring_view filePath);
    bool SelectFileInCurrentView(std::wstring_view filePath, bool beginEdit = false, bool focusItem = true);
    bool GoBack();
    bool GoForward();
    bool GoUp();
    bool Refresh();
    void FocusView();
    bool TranslateAccelerator(MSG* pMsg);

    bool CanGoBack() const noexcept;
    bool CanGoForward() const noexcept;
    const std::vector<TabHistoryItem>& History() const noexcept { return m_history; }
    int HistoryIndex() const noexcept { return m_historyIndex; }
    bool NavigateToHistoryIndex(size_t index);

    bool CanCreateNewFolder() const;
    bool CreateNewFolder(std::wstring* outCreatedPath = nullptr);

    void SetPinned(bool pinned) noexcept { m_pinned = pinned; }
    bool IsPinned() const noexcept { return m_pinned; }
    void SetFolderSizesEnabled(bool enabled) noexcept { m_folderSizesEnabled = enabled; }
    bool FolderSizesEnabled() const noexcept { return m_folderSizesEnabled; }
    void Touch() noexcept { m_lastAccessTick = GetTickCount64(); }
    ULONGLONG LastAccessTick() const noexcept { return m_lastAccessTick; }
    const std::wstring& SavedSelectedFilePath() const noexcept { return m_savedSelectedFilePath; }

    void SetCustomTitle(std::wstring title) { m_customTitle = std::move(title); }
    const std::wstring& CustomTitle() const noexcept { return m_customTitle; }
    const std::wstring& DisplayTitle() const noexcept {
        return !m_customTitle.empty() ? m_customTitle : m_title;
    }
    void SetTabColor(COLORREF color) noexcept {
        m_hasColor = true;
        m_color = color;
    }
    void ClearTabColor() noexcept {
        m_hasColor = false;
        m_color = 0;
    }
    bool HasTabColor() const noexcept { return m_hasColor; }
    COLORREF TabColor() const noexcept { return m_color; }

    uint64_t Id() const noexcept { return m_id; }
    bool IsInitialized() const noexcept { return m_initialized; }
    bool IsVisible() const noexcept { return m_visible; }
    bool HasCompletedNavigation() const noexcept { return m_navCompleteCount > 0; }
    uint32_t NavigationCompleteCount() const noexcept { return m_navCompleteCount; }
    HWND ContainerHwnd() const noexcept { return m_containerHwnd; }

    PCIDLIST_ABSOLUTE CurrentPidl() const noexcept { return m_currentPidl.get(); }
    std::wstring CurrentFileSystemPath() const;
    std::wstring SelectedItemName() const;
    std::vector<std::wstring> SelectedItemPaths() const;
    size_t GetCurrentViewItemCount() const;
    std::vector<ViewItemEntry> EnumerateCurrentViewItems(size_t maxItems = 10000,
                                                         size_t startIndex = 0,
                                                         size_t* outTotalCount = nullptr) const;
    UniquePidl ResolveFolderPidlByDisplayName(std::wstring_view displayName) const;
    bool SelectItemByAbsolutePidl(PCIDLIST_ABSOLUTE absPidl, bool focusView = false, bool focusItem = true);
    bool IsFileViewFocused() const;
    bool IsNavPaneHwnd(HWND hwnd) const;
    const std::wstring& Title() const noexcept { return m_title; }
    const std::wstring& AddressPath() const noexcept { return m_addressPath; }
    HICON Icon() const;
    const ExplorerSite* Site() const noexcept { return m_site.get(); }

    // IExplorerSiteHost
    bool OnNavigationPending(PCIDLIST_ABSOLUTE pidl) override;
    void OnViewCreated(IShellView* view) override;
    void OnNavigationComplete(PCIDLIST_ABSOLUTE pidl) override;
    void OnNavigationFailed(PCIDLIST_ABSOLUTE pidl) override;
    bool IsStatusBarVisible() const override { return m_paneVis.statusBar; }
    bool IsNavPaneVisible() const override { return m_paneVis.navPane; }
    bool IsPreviewPaneVisible() const override { return m_paneVis.previewPane; }
    bool IsDetailsPaneVisible() const override { return m_paneVis.detailsPane; }

private:
    static constexpr UINT_PTR kPendingSelectTimerId = 1;

    enum class PendingHistoryOp {
        Normal,
        Back,
        Forward,
        Jump,
    };

    void TryApplyPendingSelection();
    void ClearPendingSelection();
    void RefreshMetadataFromPidl(PCIDLIST_ABSOLUTE pidl);
    bool NavigateToHistoryIndexWithOp(size_t index, PendingHistoryOp op);
    HRESULT BrowseToIdListProgrammatic(PCUIDLIST_RELATIVE pidl, UINT flags);
    static void EnsureContainerClassRegistered(HINSTANCE hInst);
    static LRESULT CALLBACK ContainerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    uint64_t m_id = 0;
    UniquePidl m_currentPidl;
    std::wstring m_title;
    std::wstring m_customTitle;
    std::wstring m_addressPath;
    wil::unique_hicon m_icon;
    IconCache* m_iconCache = nullptr;
    HWND m_iconNotifyHwnd = nullptr;
    UINT m_iconNotifyMsg = 0;

    PaneVisibilityConfig m_paneVis;
    bool m_pinned = false;
    bool m_folderSizesEnabled = false;
    bool m_hasColor = false;
    COLORREF m_color = 0;
    ULONGLONG m_lastAccessTick = 0;
    StateChangedCallback m_onStateChanged;
    NavigationPendingCallback m_onNavigationPending;
    int m_programmaticNavDepth = 0;

    HWND m_containerHwnd = nullptr;
    wil::com_ptr<IExplorerBrowser> m_browser;
    wil::com_ptr<ExplorerSite> m_site;
    DWORD m_adviseCookie = 0;

    bool m_initialized = false;
    bool m_visible = false;
    uint32_t m_navCompleteCount = 0;
    std::wstring m_pendingSelectFilePath;
    UniquePidl m_pendingSelectChildPidl;
    std::wstring m_savedSelectedFilePath;
    int m_pendingSelectRetries = 0;
    bool m_pendingSelectEdit = false;

    std::optional<FOLDERVIEWMODE> m_savedViewMode;
    int m_savedIconSize = -1;

    std::vector<TabHistoryItem> m_history;
    int m_historyIndex = -1;
    PendingHistoryOp m_pendingHistoryOp = PendingHistoryOp::Normal;
    int m_pendingHistoryTarget = -1;
};

}  // namespace etab
