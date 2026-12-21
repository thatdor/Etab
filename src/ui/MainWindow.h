#pragma once

#include "app/AppConfig.h"
#include "app/BookmarkModel.h"
#include "app/SessionStore.h"
#include "input/AcceleratorRouter.h"
#include "input/MouseHookManager.h"
#include "integration/TrayIconManager.h"
#include "integration/WinEHook.h"
#include "ipc/IpcServer.h"
#include "search/FolderSizeCalculator.h"
#include "shell/IconCache.h"
#include "shell/PidlUtils.h"
#include "shell/TabSession.h"
#include "ui/BookmarkBar.h"
#include "ui/BookmarkPopupMenu.h"
#include "ui/CommandPaletteOverlay.h"
#include "ui/FolderSizePanel.h"
#include "ui/NavBar.h"
#include "ui/QuickSearchOverlay.h"
#include "ui/TabStrip.h"
#include "ui/Theme.h"

#include <windows.h>
#include <wil/resource.h>

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace etab {

class MainWindow final : public IAcceleratorHost, public IMouseHookHost {
public:
    explicit MainWindow(AppConfig config, std::filesystem::path dataDir = {});
    ~MainWindow() override;

    MainWindow(const MainWindow&) = delete;
    MainWindow& operator=(const MainWindow&) = delete;

    bool Create(int nCmdShow = SW_SHOW, bool enableSingleInstancePipe = true);
    void Destroy();

    size_t OpenNewTab(PCIDLIST_ABSOLUTE pidl = nullptr, bool activate = true, bool pinned = false);
    size_t OpenNewTabPath(std::wstring_view path, bool activate = true, bool pinned = false);
    size_t OpenNewTabAndSelectFile(std::wstring_view filePath, bool activate = true);
    bool SwitchToTab(size_t index);
    bool CloseTab(size_t index);
    bool ReopenClosedTab();
    bool ReopenClosedTabAt(size_t indexFromBack);
    std::optional<std::pair<int, size_t>> FindTabByPath(std::wstring_view path) const;
    bool ActivateExistingTabForPath(std::wstring_view path);

    bool ReorderTab(size_t fromIndex, size_t toIndex);
    bool TogglePinTab(size_t index);
    bool DuplicateTab(size_t index);
    bool RenameTabAlias(size_t index);
    bool SetTabAlias(size_t index, std::wstring alias);
    bool SetTabColor(size_t index, std::optional<COLORREF> color);
    void CloseOtherTabs(size_t keepIndex);
    void CloseTabsToRight(size_t index);
    bool CopyTabPath(size_t index) const;
    bool CopySelectedPathsOrCurrentFolder() const;

    // Dual-pane split view
    void ToggleSplitView();
    bool IsSplitView() const noexcept { return m_splitView; }
    int ActivePaneIndex() const noexcept { return m_activePane; }
    void SetActivePane(int paneIndex);
    size_t PaneTabCount(int paneIndex) const noexcept;
    TabSession* PaneActiveTab(int paneIndex) const noexcept;
    bool TransferSelectedToOppositePane(bool move, bool silent = false);
    bool SyncOppositePaneToActive();
    bool SwapPanesFolders();
    bool OpenSelectedOrCurrentInOppositePane();

    // Pane visibility toggles
    void ToggleBookmarkBar();
    void ToggleStatusBar();
    void ToggleNavPane();
    void TogglePreviewPane();
    void ToggleDetailsPane();
    void ToggleActiveTabFolderSizes();
    bool IsActiveTabFolderSizesEnabled() const noexcept;
    void ToggleCurrentFolderBookmark();
    bool CreateNewFolderInActiveTab(std::wstring* outCreatedPath = nullptr);

    // Workspaces
    bool SaveCurrentAsWorkspace(const std::wstring& name);
    bool SwitchToWorkspace(const std::wstring& name);
    bool DeleteWorkspace(const std::wstring& name);
    const std::vector<WorkspaceProfile>& Workspaces() const noexcept { return m_workspaces; }
    const std::wstring& ActiveWorkspaceName() const noexcept { return m_activeWorkspaceName; }

    // Memory lifecycle & shell resilience
    size_t HibernateIdleTabs(ULONGLONG idleThresholdMs);
    size_t HibernateForTray();
    size_t ValidateTabsAndRecoverInvalidPaths();
    void RequestExitApplication();

    // Session & bookmarks
    bool RestoreSession();
    void SaveSessionNow();
    bool SaveBookmarksNow();

    size_t TabCount() const noexcept { return ActivePane().tabs.size(); }
    std::optional<size_t> ActiveTabIndex() const noexcept { return ActivePane().activeIndex; }
    std::optional<size_t> FindTabIndexById(uint64_t tabId) const noexcept;
    TabSession* ActiveTab() const noexcept;
    TabSession* TabAt(size_t index) const noexcept;
    void BringToForeground();
    void RestoreFromTray();

    std::wstring ProcessPipeName() const { return m_ipcServer.ProcessPipeName(); }

    const AppConfig& Config() const noexcept { return m_config; }
    AppConfig& MutableConfig() noexcept { return m_config; }
    BookmarkModel& Bookmarks() noexcept { return m_bookmarks; }
    BookmarkMenuController& BookmarkMenu() noexcept { return m_bookmarkMenu; }
    IconCache& Icons() noexcept { return m_iconCache; }
    MouseHookManager& MouseHook() noexcept { return m_mouseHook; }
    const TabStrip& GetTabStrip() const noexcept { return m_tabStrip; }
    const NavBar& GetNavBar() const noexcept { return m_navBar; }
    NavBar& MutableNavBar() noexcept { return m_navBar; }
    const BookmarkBar& GetBookmarkBar() const noexcept { return m_bookmarkBar; }
    BookmarkBar& MutableBookmarkBar() noexcept { return m_bookmarkBar; }
    const FolderSizePanel& GetFolderSizePanel() const noexcept { return m_folderSizePanel; }
    QuickSearchOverlay& MutableQuickSearch() noexcept { return m_quickSearch; }
    CommandPaletteOverlay& MutableCommandPalette() noexcept { return m_commandPalette; }
    bool HasMainBackBuffer() const noexcept { return m_backBuffer.HasBuffer(); }
    bool OpenQuickSearch(std::wstring initialQuery = {}, bool closeOnEmptyBackspace = false);
    bool OpenCommandPalette(bool commandMode);

    HWND Hwnd() const noexcept { return m_hwnd; }

    // IAcceleratorHost
    HWND GetMainHwnd() const override { return m_hwnd; }
    HWND GetAddressEditHwnd() const override { return m_navBar.AddressEditHwnd(); }
    HWND GetQuickSearchHwnd() const override { return m_quickSearch.Hwnd(); }
    HWND GetQuickSearchEditHwnd() const override { return m_quickSearch.EditHwnd(); }
    HWND GetCommandPaletteHwnd() const override { return m_commandPalette.Hwnd(); }
    HWND GetCommandPaletteEditHwnd() const override { return m_commandPalette.EditHwnd(); }
    bool HandleAddressEditKey(const MSG& msg) override;
    bool HandleQuickSearchKey(const MSG& msg) override;
    bool HandleCommandPaletteKey(const MSG& msg) override;
    bool HandleAppShortcut(const MSG& msg) override;
    bool TryBeginQuickSearchFromKey(MSG& msg) override;
    bool TranslateActiveViewAccelerator(MSG& msg) override;

    // IMouseHookHost
    HWND GetActiveViewContainerHwnd() const override;
    bool IsAnyViewContainerHwnd(HWND hwnd) const override;
    std::wstring GetActiveFolderFileSystemPath() const override;
    BookmarkMenuController* GetBookmarkMenuController() override { return &m_bookmarkMenu; }
    bool IsBlankDoubleClickGoUpEnabled() const override { return m_config.double_click_blank_go_up; }
    void OnMouseDownInWindow(HWND hwnd) override;
    void RequestGoUpFromHook() override;
    void RequestGoBackFromHook() override;
    void RequestGoForwardFromHook() override;
    void RequestOpenBackgroundFolderFromHook(const std::wstring& path) override;
    void RequestOpenBackgroundItemFromHook(const std::wstring& itemName,
                                           const std::wstring& fallbackPath) override;

    static constexpr UINT WM_APP_GO_UP = WM_APP + 10;
    static constexpr UINT WM_APP_OPEN_BG_FOLDER = WM_APP + 11;
    static constexpr UINT WM_APP_IPC_DISPATCH = WM_APP + 12;
    static constexpr UINT WM_APP_WIN_E = WM_APP + 13;
    static constexpr UINT WM_APP_GO_BACK = WM_APP + 14;
    static constexpr UINT WM_APP_GO_FORWARD = WM_APP + 15;
    static constexpr UINT WM_APP_TRAY_ICON = WM_APP + 16;
    static constexpr UINT WM_APP_TAB_ICON_READY = WM_APP + 17;
    static constexpr UINT WM_APP_QS_CHUNK = WM_APP + 18;
    static constexpr UINT WM_APP_OPEN_BG_ITEM = WM_APP + 19;
    static constexpr UINT WM_APP_REDIRECT_NAV_TO_RIGHT = WM_APP + 20;
    static constexpr UINT WM_APP_FOLDER_SIZE_UPDATE = WM_APP + 21;

private:
    struct PaneState {
        std::vector<std::unique_ptr<TabSession>> tabs;
        std::optional<size_t> activeIndex;
    };

    struct RecentLocation {
        std::wstring title;
        std::wstring path;
    };

    struct BgItemRequest {
        std::wstring itemName;
        std::wstring fallbackPath;
    };

    struct QuickSearchSnapshotCache {
        std::wstring folderKey;
        FILETIME dirMtime{};
        ULONGLONG cacheTick = 0;
        size_t itemCount = 0;
        bool complete = false;
        std::vector<ViewItemEntry> items;
    };

    struct ClosedTabEntry {
        UniquePidl pidl;
        std::wstring title;
        std::wstring path;
    };

    PaneState& ActivePane() noexcept { return m_panes[m_splitView ? m_activePane : 0]; }
    const PaneState& ActivePane() const noexcept { return m_panes[m_splitView ? m_activePane : 0]; }

    int Scale(int dip) const noexcept;
    PaneVisibilityConfig CurrentPaneVisibility(int paneIndex = 0) const noexcept;
    void ApplyPaneVisibilityToAllTabs();
    void UpdateTrayPresence();

    std::string HandleIpcJson(const std::string& requestJson);
    void ShowSettingsMenu(POINT screenPt);
    void ShowRecentLocationsMenu(POINT screenPt);
    void ShowTabListMenu(POINT screenPt);
    void RecordRecentLocation(const std::wstring& title, const std::wstring& path);
    void OpenSettingsPage();
    void ImportOneCommanderBookmarks();
    void LaunchTerminalInFolder(const std::wstring& cwd, const std::wstring& tool = L"cmd");

    void EnsureSessionWorkerStarted();
    void StopSessionWorker();
    void SaveSessionAsync();
    size_t InsertTabInPane(int paneIndex, PCIDLIST_ABSOLUTE pidl, bool pinned);
    size_t InsertTab(PCIDLIST_ABSOLUTE pidl, bool pinned);
    bool SwitchToTabInPane(int paneIndex, size_t index, bool focusView);
    void ApplySessionState(const SessionState& state, bool applyWindowPlacement);

    void LayoutChildren();
    void LayoutSplitPanes();
    RECT ComputeViewAreaBounds() const;
    RECT ComputePaneViewBounds(int paneIndex) const;
    RECT ComputeViewBounds() const;
    RECT ComputeViewBoundsScreen() const;
    void PaintMainWindow(HDC hdc);
    void SyncUiWithActiveTab();
    void SyncFolderSizePanel(bool forceRescan = false);
    void RefreshTabStrip();
    void OnTabStateChanged(uint64_t tabId);
    bool OnTabNavigationPending(uint64_t tabId, PCIDLIST_ABSOLUTE pidl);
    void ShowTabContextMenu(size_t index, POINT screenPt);
    void EnforceMaxLiveTabs();
    bool TryHandleAddressCommand(std::wstring_view input);
    bool HandleTabTearOffOrMerge(size_t tabIndex, POINT screenPt);
    void ProcessQuickSearchChunk();
    void InvalidateQuickSearchCache();

    void ScheduleSessionSave();
    void SyncActiveWorkspaceIfNeeded(const SessionState& snapshot, bool async);
    void UpdateIdleHibernateTimer();
    void ArmTrayHibernateTimer();
    void TrimWorkingSet() noexcept;
    SessionState BuildSessionState() const;
    void ApplyWindowPlacement(const WindowPlacementState& wp);
    void UpdateWindowIcons();

    static void EnsureClassRegistered(HINSTANCE hInst);
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    AppConfig m_config;
    std::filesystem::path m_dataDir;
    std::filesystem::path m_configPath;
    std::filesystem::path m_sessionPath;
    std::filesystem::path m_bookmarksPath;
    std::filesystem::path m_workspacesPath;

    HWND m_hwnd = nullptr;
    UINT m_dpi = 96;
    UINT m_msgTaskbarCreated = 0;
    bool m_forceQuit = false;
    wil::unique_hicon m_appIconBig;
    wil::unique_hicon m_appIconSmall;
    wil::unique_hfont m_paneHeaderFont;

    IconCache m_iconCache;
    BookmarkModel m_bookmarks;
    BookmarkMenuController m_bookmarkMenu;
    MouseHookManager m_mouseHook;
    WinEHook m_winEHook;
    TrayIconManager m_trayIcon;
    IpcServer m_ipcServer;

    TabStrip m_tabStrip;
    NavBar m_navBar;
    BookmarkBar m_bookmarkBar;
    FolderSizeCalculator m_folderSizeCalc;
    FolderSizePanel m_folderSizePanel;
    uint64_t m_folderSizeTabId = 0;
    std::wstring m_folderSizePath;
    QuickSearchOverlay m_quickSearch;
    CommandPaletteOverlay m_commandPalette;
    std::wstring m_quickSearchFolderKey;
    QuickSearchSnapshotCache m_qsCache;
    size_t m_qsChunkNextIndex = 0;
    size_t m_qsChunkTotalCount = 0;
    uint64_t m_qsChunkTabId = 0;
    std::wstring m_qsChunkFolderKey;

    PaneState m_panes[2];
    bool m_splitView = false;
    double m_splitRatio = 0.5;
    int m_activePane = 0;
    RECT m_paneHeaderRect[2]{};
    RECT m_paneCloseRightRect{};
    RECT m_splitterRect{};
    bool m_draggingSplitter = false;
    bool m_hoverSplitter = false;
    bool m_trackingMouse = false;
    bool m_trackingNcMouse = false;
    bool m_maxBtnPressed = false;
    ULONGLONG m_lastNavPaneInteractTick = 0;
    UniquePidl m_pendingRightNavPidl;

    std::vector<WorkspaceProfile> m_workspaces;
    std::wstring m_activeWorkspaceName;
    std::deque<ClosedTabEntry> m_closedTabs;
    std::deque<RecentLocation> m_recentLocations;
    std::deque<std::wstring> m_pendingBgFolders;
    std::deque<BgItemRequest> m_pendingBgItems;
    uint64_t m_nextTabId = 1;
    bool m_sessionDirty = false;
    GdiBackBuffer m_backBuffer;

    std::thread m_sessionWorker;
    std::mutex m_sessionMutex;
    std::condition_variable m_sessionCv;
    std::optional<SessionState> m_pendingSessionSave;
    std::optional<std::vector<WorkspaceProfile>> m_pendingWorkspacesSave;
    bool m_sessionWorkerStop = false;
    bool m_sessionSaveInProgress = false;
};

}  // namespace etab
