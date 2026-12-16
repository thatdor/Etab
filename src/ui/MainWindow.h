#pragma once

#include "app/AppConfig.h"
#include "app/BookmarkModel.h"
#include "app/SessionStore.h"
#include "input/AcceleratorRouter.h"
#include "input/MouseHookManager.h"
#include "integration/WinEHook.h"
#include "ipc/IpcServer.h"
#include "shell/IconCache.h"
#include "shell/PidlUtils.h"
#include "shell/TabSession.h"
#include "ui/BookmarkBar.h"
#include "ui/BookmarkPopupMenu.h"
#include "ui/NavBar.h"
#include "ui/QuickSearchOverlay.h"
#include "ui/TabStrip.h"

#include <windows.h>
#include <wil/resource.h>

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

    bool ReorderTab(size_t fromIndex, size_t toIndex);
    bool TogglePinTab(size_t index);
    void CloseOtherTabs(size_t keepIndex);
    void CloseTabsToRight(size_t index);
    bool CopyTabPath(size_t index) const;
    bool CopySelectedPathsOrCurrentFolder() const;

    void ToggleBookmarkBar();
    void ToggleCurrentFolderBookmark();
    bool CreateNewFolderInActiveTab(std::wstring* outCreatedPath = nullptr);

    bool RestoreSession();
    void SaveSessionNow();
    bool SaveBookmarksNow();

    size_t TabCount() const noexcept { return m_tabs.size(); }
    std::optional<size_t> ActiveTabIndex() const noexcept { return m_activeIndex; }
    std::optional<size_t> FindTabIndexById(uint64_t tabId) const noexcept;
    TabSession* ActiveTab() const noexcept;
    TabSession* TabAt(size_t index) const noexcept;
    void BringToForeground();

    std::wstring ProcessPipeName() const { return m_ipcServer.ProcessPipeName(); }

    BookmarkModel& Bookmarks() noexcept { return m_bookmarks; }
    BookmarkMenuController& BookmarkMenu() noexcept { return m_bookmarkMenu; }
    IconCache& Icons() noexcept { return m_iconCache; }
    MouseHookManager& MouseHook() noexcept { return m_mouseHook; }
    const TabStrip& GetTabStrip() const noexcept { return m_tabStrip; }
    const NavBar& GetNavBar() const noexcept { return m_navBar; }
    const BookmarkBar& GetBookmarkBar() const noexcept { return m_bookmarkBar; }
    BookmarkBar& MutableBookmarkBar() noexcept { return m_bookmarkBar; }
    QuickSearchOverlay& MutableQuickSearch() noexcept { return m_quickSearch; }
    bool OpenQuickSearch(std::wstring initialQuery = {}, bool closeOnEmptyBackspace = false);

    HWND Hwnd() const noexcept { return m_hwnd; }

    // IAcceleratorHost
    HWND GetMainHwnd() const override { return m_hwnd; }
    HWND GetAddressEditHwnd() const override { return m_navBar.AddressEditHwnd(); }
    HWND GetQuickSearchHwnd() const override { return m_quickSearch.Hwnd(); }
    HWND GetQuickSearchEditHwnd() const override { return m_quickSearch.EditHwnd(); }
    bool HandleAddressEditKey(const MSG& msg) override;
    bool HandleQuickSearchKey(const MSG& msg) override;
    bool HandleAppShortcut(const MSG& msg) override;
    bool TryBeginQuickSearchFromKey(MSG& msg) override;
    bool TranslateActiveViewAccelerator(MSG& msg) override;

    // IMouseHookHost
    HWND GetActiveViewContainerHwnd() const override;
    std::wstring GetActiveFolderFileSystemPath() const override;
    BookmarkMenuController* GetBookmarkMenuController() override { return &m_bookmarkMenu; }
    bool IsBlankDoubleClickGoUpEnabled() const override { return m_config.double_click_blank_go_up; }
    void RequestGoUpFromHook() override;
    void RequestGoBackFromHook() override;
    void RequestGoForwardFromHook() override;
    void RequestOpenBackgroundFolderFromHook(const std::wstring& path) override;

    static constexpr UINT WM_APP_GO_UP = WM_APP + 10;
    static constexpr UINT WM_APP_OPEN_BG_FOLDER = WM_APP + 11;
    static constexpr UINT WM_APP_IPC_DISPATCH = WM_APP + 12;
    static constexpr UINT WM_APP_WIN_E = WM_APP + 13;
    static constexpr UINT WM_APP_GO_BACK = WM_APP + 14;
    static constexpr UINT WM_APP_GO_FORWARD = WM_APP + 15;

private:
    struct RecentLocation {
        std::wstring title;
        std::wstring path;
    };

    std::string HandleIpcJson(const std::string& requestJson);
    void ShowSettingsMenu(POINT screenPt);
    void ShowRecentLocationsMenu(POINT screenPt);
    void RecordRecentLocation(const std::wstring& title, const std::wstring& path);
    void OpenSettingsPage();
    void ImportOneCommanderBookmarks();
    void SaveSessionAsync();
    void JoinSessionSaveThread();
    size_t InsertTab(PCIDLIST_ABSOLUTE pidl, bool pinned);
    void LayoutChildren();
    RECT ComputeViewBounds() const;
    RECT ComputeViewBoundsScreen() const;
    void SyncUiWithActiveTab();
    void RefreshTabStrip();
    void OnTabStateChanged(uint64_t tabId);
    void ShowTabContextMenu(size_t index, POINT screenPt);
    void EnforceMaxLiveTabs();
    bool TryHandleAddressCommand(std::wstring_view input);

    void ScheduleSessionSave();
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

    HWND m_hwnd = nullptr;
    UINT m_dpi = 96;
    wil::unique_hicon m_appIconBig;
    wil::unique_hicon m_appIconSmall;

    IconCache m_iconCache;
    BookmarkModel m_bookmarks;
    BookmarkMenuController m_bookmarkMenu;
    MouseHookManager m_mouseHook;
    WinEHook m_winEHook;
    IpcServer m_ipcServer;

    TabStrip m_tabStrip;
    NavBar m_navBar;
    BookmarkBar m_bookmarkBar;
    QuickSearchOverlay m_quickSearch;
    std::wstring m_quickSearchFolderKey;

    std::vector<std::unique_ptr<TabSession>> m_tabs;
    std::optional<size_t> m_activeIndex;
    std::deque<UniquePidl> m_closedTabs;
    std::deque<RecentLocation> m_recentLocations;
    std::deque<std::wstring> m_pendingBgFolders;
    uint64_t m_nextTabId = 1;
    bool m_sessionDirty = false;
    std::mutex m_sessionSaveMutex;
    std::thread m_sessionSaveThread;
};

}  // namespace etab
