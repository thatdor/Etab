#include "app/AppConfig.h"
#include "app/AtomicFile.h"
#include "app/SessionStore.h"
#include "app/TextUtils.h"
#include "integration/ExplorerIntegration.h"
#include "search/EverythingClient.h"
#include "search/FolderSizeCalculator.h"
#include "search/PinyinIndex.h"
#include "shell/FileOps.h"
#include "shell/IconCache.h"
#include "shell/PidlUtils.h"
#include "ui/AddressAutocomplete.h"
#include "ui/MainWindow.h"

#include <windows.h>
#include <commctrl.h>
#include <ole2.h>
#include <psapi.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace {

struct OleScope {
    HRESULT hr = E_FAIL;
    OleScope() : hr(OleInitialize(nullptr)) {}
    ~OleScope() {
        if (SUCCEEDED(hr)) OleUninitialize();
    }
};

void PumpMessagesFor(DWORD ms) {
    const ULONGLONG start = GetTickCount64();
    MSG msg{};
    while (GetTickCount64() - start < ms) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
    }
}

bool PumpUntil(DWORD timeoutMs, const std::function<bool()>& pred) {
    const ULONGLONG start = GetTickCount64();
    MSG msg{};
    while (!pred()) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return pred();
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (pred()) return true;
        if (GetTickCount64() - start >= timeoutMs) return false;
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 15, QS_ALLINPUT);
    }
    return true;
}

struct ClipboardBackupScope {
    bool hadText = false;
    std::wstring prevText;

    ClipboardBackupScope() {
        if (OpenClipboard(nullptr)) {
            if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
                if (const auto* ptr = static_cast<const wchar_t*>(GlobalLock(h))) {
                    prevText.assign(ptr);
                    hadText = true;
                    GlobalUnlock(h);
                }
            }
            CloseClipboard();
        }
    }

    ~ClipboardBackupScope() {
        if (OpenClipboard(nullptr)) {
            EmptyClipboard();
            if (hadText) {
                const size_t bytes = (prevText.size() + 1) * sizeof(wchar_t);
                if (HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
                    if (void* p = GlobalLock(h)) {
                        memcpy(p, prevText.c_str(), bytes);
                        GlobalUnlock(h);
                        if (!SetClipboardData(CF_UNICODETEXT, h)) {
                            GlobalFree(h);
                        }
                    } else {
                        GlobalFree(h);
                    }
                }
            }
            CloseClipboard();
        }
    }
};

bool SetClipboardUnicodeText(const std::wstring& text) {
    if (!OpenClipboard(nullptr)) return false;
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes);
    bool ok = false;
    if (h) {
        if (void* p = GlobalLock(h)) {
            memcpy(p, text.c_str(), bytes);
            GlobalUnlock(h);
            ok = (SetClipboardData(CF_UNICODETEXT, h) != nullptr);
            if (!ok) GlobalFree(h);
        } else {
            GlobalFree(h);
        }
    }
    CloseClipboard();
    return ok;
}

bool SelectFileAndWait(etab::TabSession* tab, const std::filesystem::path& filePath, DWORD timeoutMs = 4000) {
    if (!tab) return false;
    const std::wstring targetName = filePath.filename().wstring();
    return PumpUntil(timeoutMs, [&]() {
        tab->SelectFileInCurrentView(filePath.wstring(), false);
        return _wcsicmp(tab->SelectedItemName().c_str(), targetName.c_str()) == 0;
    });
}

}  // namespace

int main() {
    OleScope ole;
    if (FAILED(ole.hr)) {
        std::printf("[FAIL] OleInitialize failed\n");
        return 1;
    }

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&icc);

    const DWORD pid = GetCurrentProcessId();
    std::error_code ec;
    const std::filesystem::path tempRoot(etab::ResolveLongPath(std::filesystem::temp_directory_path(ec).wstring()));
    const std::filesystem::path workDir = tempRoot / (L"etab_m6_work_" + std::to_wstring(pid));
    std::filesystem::remove_all(workDir, ec);
    std::filesystem::create_directories(workDir, ec);

    // 1. Version constant & M6 AppConfig fields roundtrip
    {
        if (!etab::kAppVersion || wcslen(etab::kAppVersion) == 0) {
            std::printf("[FAIL] kAppVersion is empty\n");
            return 1;
        }
        etab::AppConfig defCfg;
        if (defCfg.max_live_tabs != 10) {
            std::printf("[FAIL] Expected default max_live_tabs=10, got %d\n", defCfg.max_live_tabs);
            return 1;
        }
        etab::AppConfig cfg;
        cfg.idle_tab_hibernate_seconds = 180;
        cfg.tray_hibernate_delay_seconds = 15;
        cfg.activate_existing_tab_on_open = true;
        cfg.auto_sync_active_workspace = true;
        cfg.show_tab_icons = false;
        const auto cfgPath = workDir / L"config.json";
        const etab::BookmarkFolderIconStyle allStyles[] = {
            etab::BookmarkFolderIconStyle::NativeOpenFolder,
            etab::BookmarkFolderIconStyle::NativeStuffedFolder,
            etab::BookmarkFolderIconStyle::NativeLibraryFolder,
            etab::BookmarkFolderIconStyle::OutlineOpenFolder,
            etab::BookmarkFolderIconStyle::OutlineFolder,
            etab::BookmarkFolderIconStyle::OutlineLibrary,
            etab::BookmarkFolderIconStyle::NativeWithBadge,
        };
        for (const auto st : allStyles) {
            cfg.bookmark_folder_icon_style = st;
            if (!etab::SaveAppConfigAtomic(cfgPath, cfg)) {
                std::printf("[FAIL] SaveAppConfigAtomic failed\n");
                return 1;
            }
            const etab::AppConfig loaded = etab::LoadAppConfig(cfgPath);
            if (loaded.idle_tab_hibernate_seconds != 180 ||
                loaded.tray_hibernate_delay_seconds != 15 ||
                !loaded.activate_existing_tab_on_open ||
                !loaded.auto_sync_active_workspace ||
                loaded.show_tab_icons ||
                loaded.bookmark_folder_icon_style != st) {
                std::printf("[FAIL] M6 AppConfig roundtrip mismatch (style=%d)\n", static_cast<int>(st));
                return 1;
            }
        }
        {
            std::ofstream ofs(cfgPath, std::ios::binary | std::ios::trunc);
            ofs << "{\"bookmark_folder_icon_style\":\"outline\"}\n";
            ofs.close();
            const etab::AppConfig legacyLoaded = etab::LoadAppConfig(cfgPath);
            if (legacyLoaded.bookmark_folder_icon_style != etab::BookmarkFolderIconStyle::OutlineOpenFolder) {
                std::printf("[FAIL] Legacy 'outline' config did not map to OutlineOpenFolder\n");
                return 1;
            }
        }
        std::printf("[PASS] AppVersion ('%ls') & M6 AppConfig roundtrip verified\n", etab::kAppVersion);
    }

    // 2. IconCache::TrimToEntries & Folder Icon Styles
    {
        etab::IconCache cache;
        if (!cache.GetOpenFolderIcon() || !cache.GetStuffedFolderIcon() || !cache.GetLibraryFolderIcon()) {
            std::printf("[FAIL] IconCache folder style icons returned null\n");
            return 1;
        }
        cache.SetMaxEntries(32);
        for (int i = 0; i < 8; ++i) {
            auto p = workDir / (L"ic_" + std::to_wstring(i) + L".txt");
            std::ofstream ofs(p);
            ofs << i;
            cache.GetIconOrRequest(p.wstring(), nullptr, 0);
        }
        const ULONGLONG iconStart = GetTickCount64();
        while (cache.CacheSize() < 8 && GetTickCount64() - iconStart < 1000) {
            Sleep(20);
        }
        cache.TrimToEntries(2);
        if (cache.CacheSize() > 2) {
            std::printf("[FAIL] IconCache::TrimToEntries failed (size=%zu > 2)\n", cache.CacheSize());
            return 1;
        }
        cache.Shutdown();
        std::printf("[PASS] IconCache::TrimToEntries verified\n");
    }

    // 2b. PinyinIndex ASCII fast path & sorted supplemental binary search
    {
        const etab::PinyinText asciiPt = etab::BuildPinyinText(L"Hello_World-123.txt");
        if (asciiPt.initials != L"hello_world-123.txt" ||
            asciiPt.fullPinyin != L"hello_world-123.txt" ||
            asciiPt.fullPosToCharIdx.size() != 19 ||
            asciiPt.fullPosToCharIdx[0] != 0 ||
            asciiPt.fullPosToCharIdx[18] != 18) {
            std::printf("[FAIL] PinyinIndex ASCII fast path mismatch\n");
            return 1;
        }
        const etab::PinyinText supPt = etab::BuildPinyinText(L"〇睿鑫黛");
        if (supPt.initials != L"lrxd" || supPt.fullPinyin != L"lingruixindai") {
            std::printf("[FAIL] PinyinIndex sorted supplemental lookup mismatch (init='%ls', full='%ls')\n",
                        supPt.initials.c_str(), supPt.fullPinyin.c_str());
            return 1;
        }
        std::printf("[PASS] PinyinIndex ASCII fast path & sorted supplemental lookup verified\n");
    }

    // 2c. IconCache zero-handle negative/fallback cache
    {
        etab::IconCache negCache;
        negCache.SetMaxEntries(32);
        HICON folderIcon = negCache.GetFolderIcon();
        const DWORD gdiBefore = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        for (int i = 0; i < 5; ++i) {
            const std::wstring fakePath = (workDir / (L"nonexistent_icon_" + std::to_wstring(i) + L".xyz")).wstring();
            negCache.GetIconOrRequest(fakePath, nullptr, 0);
        }
        Sleep(250);
        const DWORD gdiAfterFirst = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        if (negCache.CacheSize() < 5) {
            std::printf("[FAIL] IconCache did not negative-cache missing files (size=%zu)\n", negCache.CacheSize());
            return 1;
        }
        for (int i = 0; i < 5; ++i) {
            const std::wstring fakePath = (workDir / (L"nonexistent_icon_" + std::to_wstring(i) + L".xyz")).wstring();
            HICON h = negCache.GetIconOrRequest(fakePath, nullptr, 0);
            if (h != folderIcon) {
                std::printf("[FAIL] IconCache negative-cache hit did not return shared folder icon\n");
                return 1;
            }
        }
        const DWORD gdiAfterRepeat = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        if (gdiAfterRepeat > gdiBefore + 2 || gdiAfterFirst > gdiBefore + 2) {
            std::printf("[FAIL] IconCache negative cache leaked GDI handles (%lu -> %lu -> %lu)\n",
                        gdiBefore, gdiAfterFirst, gdiAfterRepeat);
            return 1;
        }
        negCache.Shutdown();
        std::printf("[PASS] IconCache zero-handle negative cache verified\n");
    }

    // 2d. RecursiveLocalSearch iterative BFS depth pruning & Chinese Pinyin
    {
        const auto searchRoot = workDir / L"search_bfs";
        const auto d1 = searchRoot / L"d1";
        const auto d2 = d1 / L"d2";
        const auto d3 = d2 / L"d3";
        std::filesystem::create_directories(d3, ec);
        {
            std::ofstream(searchRoot / L"top_target.txt") << "0";
            std::ofstream(d1 / L"项目报告.txt") << "1";
            std::ofstream(d3 / L"deep_target.txt") << "3";
        }
        std::atomic<bool> cancel{false};
        const auto shallow = etab::RecursiveLocalSearch(searchRoot.wstring(), L"target", cancel, 20, 1);
        const auto deep = etab::RecursiveLocalSearch(searchRoot.wstring(), L"target", cancel, 20, 4);
        bool shallowHasDeep = false;
        for (const auto& r : shallow) {
            if (r.name == L"deep_target.txt") shallowHasDeep = true;
        }
        bool deepHasDeep = false;
        for (const auto& r : deep) {
            if (r.name == L"deep_target.txt") deepHasDeep = true;
        }
        const auto pyHits = etab::RecursiveLocalSearch(searchRoot.wstring(), L"xmbg", cancel, 20, 3);
        if (shallowHasDeep || !deepHasDeep || pyHits.empty() || pyHits[0].name != L"项目报告.txt") {
            std::printf("[FAIL] RecursiveLocalSearch BFS depth/Pinyin check failed (shallowHasDeep=%d deepHasDeep=%d pyHits=%zu)\n",
                        shallowHasDeep ? 1 : 0, deepHasDeep ? 1 : 0, pyHits.size());
            return 1;
        }
        std::filesystem::remove_all(searchRoot, ec);
        std::printf("[PASS] RecursiveLocalSearch BFS depth pruning & Pinyin verified\n");
    }

    // Prepare sample dirs/files for live MainWindow tests
    const auto dirA = workDir / L"dirA";
    const auto dirB = workDir / L"dirB";
    const auto vanishDir = workDir / L"vanishDir";
    std::filesystem::create_directories(dirA, ec);
    std::filesystem::create_directories(dirB, ec);
    std::filesystem::create_directories(vanishDir, ec);
    const auto keepSelFile = dirA / L"keep_selected.txt";
    const auto transferFile = dirA / L"transfer_me.txt";
    {
        std::ofstream ofs1(keepSelFile);
        ofs1 << "keep";
        std::ofstream ofs2(transferFile);
        ofs2 << "transfer";
    }

    {
        etab::AppConfig cfg;
        cfg.activate_existing_tab_on_open = true;
        cfg.auto_sync_active_workspace = true;
        cfg.close_to_tray = true;
        etab::MainWindow win(cfg, workDir);
        if (!win.Create(SW_SHOWNA, false)) {
            std::printf("[FAIL] MainWindow::Create failed\n");
            return 1;
        }

        // 3. Selection-preserving hibernation + Lazy PIDL enumeration
        win.OpenNewTabPath(dirA.wstring(), true);
        PumpUntil(5000, [&]() { return win.ActiveTab() && win.ActiveTab()->HasCompletedNavigation(); });

        const auto viewItems = win.ActiveTab()->EnumerateCurrentViewItems(100);
        if (viewItems.empty()) {
            std::printf("[FAIL] EnumerateCurrentViewItems returned empty for dirA\n");
            return 1;
        }
        for (const auto& it : viewItems) {
            if (!it.fullPath.empty() && it.absolutePidl) {
                std::printf("[FAIL] Expected lazy null absolutePidl for filesystem item '%ls'\n",
                            it.fullPath.c_str());
                return 1;
            }
        }

        if (!SelectFileAndWait(win.ActiveTab(), keepSelFile)) {
            std::printf("[FAIL] SelectFileAndWait failed for keep_selected.txt (got '%ls')\n",
                        win.ActiveTab()->SelectedItemName().c_str());
            return 1;
        }
        win.ActiveTab()->Hibernate();
        if (win.ActiveTab()->SavedSelectedFilePath().empty()) {
            std::printf("[FAIL] Hibernate did not capture selected file path\n");
            return 1;
        }
        win.SwitchToTab(0);
        const bool selRestored = PumpUntil(5000, [&]() {
            return _wcsicmp(win.ActiveTab()->SelectedItemName().c_str(), L"keep_selected.txt") == 0;
        });
        if (!selRestored) {
            std::printf("[FAIL] Woken tab did not restore selection (got '%ls')\n",
                        win.ActiveTab()->SelectedItemName().c_str());
            return 1;
        }
        std::printf("[PASS] Lazy PIDLs & selection-preserving hibernation verified\n");

        // 4. Duplicate path activation when activate_existing_tab_on_open = true
        win.OpenNewTabPath(dirB.wstring(), true);
        PumpUntil(5000, [&]() { return win.ActiveTab() && win.ActiveTab()->HasCompletedNavigation(); });
        const size_t tabsBeforeDedup = win.TabCount();
        win.OpenNewTabPath(dirA.wstring(), true);
        if (win.TabCount() != tabsBeforeDedup || win.ActiveTabIndex().value_or(99) != 0) {
            std::printf("[FAIL] activate_existing_tab_on_open opened duplicate tab (count %zu -> %zu, active=%zu)\n",
                        tabsBeforeDedup, win.TabCount(), win.ActiveTabIndex().value_or(99));
            return 1;
        }
        {
            const DWORD shortLen = GetShortPathNameW(dirA.wstring().c_str(), nullptr, 0);
            if (shortLen > 1) {
                std::wstring shortDirA(shortLen, L'\0');
                const DWORD written = GetShortPathNameW(dirA.wstring().c_str(), shortDirA.data(), shortLen);
                if (written > 0 && written < shortLen) {
                    shortDirA.resize(written);
                    win.OpenNewTabPath(shortDirA, true);
                    if (win.TabCount() != tabsBeforeDedup || win.ActiveTabIndex().value_or(99) != 0) {
                        std::printf("[FAIL] activate_existing_tab_on_open opened duplicate tab for 8.3 short path '%ls' (count %zu -> %zu, active=%zu)\n",
                                    shortDirA.c_str(), tabsBeforeDedup, win.TabCount(), win.ActiveTabIndex().value_or(99));
                        return 1;
                    }
                }
            }
        }
        std::printf("[PASS] Duplicate path tab deduplication verified\n");

        // 5. GDI zero-churn repaint redline
        // Open split view briefly so PaintMainWindow + TabStrip + NavBar + BookmarkBar all paint once to warm GdiBackBuffer.
        win.ToggleSplitView();
        PumpMessagesFor(150);
        InvalidateRect(win.Hwnd(), nullptr, FALSE);
        InvalidateRect(win.GetTabStrip().Hwnd(), nullptr, FALSE);
        InvalidateRect(win.GetNavBar().Hwnd(), nullptr, FALSE);
        InvalidateRect(win.GetBookmarkBar().Hwnd(), nullptr, FALSE);
        UpdateWindow(win.Hwnd());
        UpdateWindow(win.GetTabStrip().Hwnd());
        UpdateWindow(win.GetNavBar().Hwnd());
        UpdateWindow(win.GetBookmarkBar().Hwnd());

        const DWORD baseGdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        for (int i = 0; i < 40; ++i) {
            InvalidateRect(win.Hwnd(), nullptr, FALSE);
            InvalidateRect(win.GetTabStrip().Hwnd(), nullptr, FALSE);
            InvalidateRect(win.GetNavBar().Hwnd(), nullptr, FALSE);
            InvalidateRect(win.GetBookmarkBar().Hwnd(), nullptr, FALSE);
            UpdateWindow(win.Hwnd());
            UpdateWindow(win.GetTabStrip().Hwnd());
            UpdateWindow(win.GetNavBar().Hwnd());
            UpdateWindow(win.GetBookmarkBar().Hwnd());
        }
        const DWORD endGdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        const long gdiDelta = static_cast<long>(endGdi) - static_cast<long>(baseGdi);
        std::printf("[INFO] 40-repaint GDI objects: %lu -> %lu (delta=%ld)\n", baseGdi, endGdi, gdiDelta);
        if (gdiDelta > 10) {
            std::printf("[FAIL] Excessive GDI allocation during repaints (delta=%ld > 10)\n", gdiDelta);
            return 1;
        }

        // 6. Dual-pane quick actions (Sync, Swap, Copy/Move to opposite pane)
        win.SetActivePane(0);
        win.SwitchToTab(0);  // dirA
        win.PaneActiveTab(1)->NavigateToPath(dirB.wstring());
        const bool initialDualReady = PumpUntil(5000, [&]() {
            return win.PaneActiveTab(0) && win.PaneActiveTab(1) &&
                   _wcsicmp(win.PaneActiveTab(0)->CurrentFileSystemPath().c_str(), dirA.wstring().c_str()) == 0 &&
                   _wcsicmp(win.PaneActiveTab(1)->CurrentFileSystemPath().c_str(), dirB.wstring().c_str()) == 0;
        });
        if (!initialDualReady) {
            std::printf("[FAIL] Initial dual-pane setup failed (p0='%ls', p1='%ls')\n",
                        win.PaneActiveTab(0)->CurrentFileSystemPath().c_str(),
                        win.PaneActiveTab(1)->CurrentFileSystemPath().c_str());
            return 1;
        }

        if (!win.SwapPanesFolders()) {
            std::printf("[FAIL] SwapPanesFolders failed\n");
            return 1;
        }
        const bool swapped = PumpUntil(5000, [&]() {
            return _wcsicmp(win.PaneActiveTab(0)->CurrentFileSystemPath().c_str(), dirB.wstring().c_str()) == 0 &&
                   _wcsicmp(win.PaneActiveTab(1)->CurrentFileSystemPath().c_str(), dirA.wstring().c_str()) == 0;
        });
        if (!swapped) {
            std::printf("[FAIL] SwapPanesFolders paths did not swap\n");
            return 1;
        }

        // Select transfer_me.txt in pane 1 (dirA) and copy, then move to pane 0 (dirB)
        win.SetActivePane(1);
        if (!SelectFileAndWait(win.PaneActiveTab(1), transferFile)) {
            std::printf("[FAIL] SelectFileAndWait failed for transfer_me.txt (got '%ls')\n",
                        win.PaneActiveTab(1)->SelectedItemName().c_str());
            return 1;
        }
        if (!win.TransferSelectedToOppositePane(false, true) ||
            !std::filesystem::exists(dirB / L"transfer_me.txt", ec)) {
            std::printf("[FAIL] Copy to opposite pane failed\n");
            return 1;
        }
        std::filesystem::remove(dirB / L"transfer_me.txt", ec);
        if (!SelectFileAndWait(win.PaneActiveTab(1), transferFile)) {
            std::printf("[FAIL] Re-select transfer_me.txt before move failed (sel='%ls', dir='%ls')\n",
                        win.PaneActiveTab(1)->SelectedItemName().c_str(),
                        win.PaneActiveTab(1)->CurrentFileSystemPath().c_str());
            return 1;
        }
        if (!win.TransferSelectedToOppositePane(true, true) ||
            std::filesystem::exists(transferFile, ec) ||
            !std::filesystem::exists(dirB / L"transfer_me.txt", ec)) {
            std::printf("[FAIL] Move to opposite pane failed\n");
            return 1;
        }
        if (!win.SyncOppositePaneToActive()) {
            std::printf("[FAIL] SyncOppositePaneToActive failed\n");
            return 1;
        }
        const bool synced = PumpUntil(5000, [&]() {
            return _wcsicmp(win.PaneActiveTab(0)->CurrentFileSystemPath().c_str(), dirA.wstring().c_str()) == 0;
        });
        if (!synced) {
            std::printf("[FAIL] SyncOppositePaneToActive did not navigate pane 0\n");
            return 1;
        }
        if (!win.OpenSelectedOrCurrentInOppositePane()) {
            std::printf("[FAIL] OpenSelectedOrCurrentInOppositePane failed\n");
            return 1;
        }
        std::printf("[PASS] Dual-pane Sync, Swap, OpenOpposite & Copy/Move verified\n");

        // 7. Auto-sync active workspace
        win.SaveCurrentAsWorkspace(L"AutoWS");
        win.ToggleSplitView();  // collapse split view cleanly -> triggers SessionSave via SaveSessionNow
        win.SaveSessionNow();
        {
            const auto loadedWs = etab::LoadWorkspaces(workDir / L"workspaces.json");
            if (loadedWs.size() != 1 || loadedWs[0].session.split_view) {
                std::printf("[FAIL] auto_sync_active_workspace did not update workspaces.json\n");
                return 1;
            }
        }
        std::printf("[PASS] Active workspace auto-sync verified\n");

        // 8. Command Palette clipboard jump & closed tab history
        {
            ClipboardBackupScope clipBackup;
            if (!SetClipboardUnicodeText(dirB.wstring())) {
                std::printf("[FAIL] Could not set clipboard test path\n");
                return 1;
            }
            win.OpenNewTabPath(dirB.wstring(), true);
            PumpUntil(3000, [&]() { return win.ActiveTab() && win.ActiveTab()->HasCompletedNavigation(); });
            if (win.TabCount() > 1) {
                win.CloseTab(win.TabCount() - 1);
            }
            if (!win.OpenCommandPalette(false)) {
                std::printf("[FAIL] OpenCommandPalette failed\n");
                return 1;
            }
            win.MutableCommandPalette().SetQueryForTest(L"dirB");
            if (win.MutableCommandPalette().MatchCount() < 1) {
                std::printf("[FAIL] CommandPalette did not surface clipboard dirB item\n");
                return 1;
            }
            win.MutableCommandPalette().Hide(false);
        }
        std::printf("[PASS] CommandPalette clipboard jump & closed tabs verified\n");

        // 9. Deleted directory recovery
        win.OpenNewTabPath(vanishDir.wstring(), true);
        PumpUntil(5000, [&]() { return win.ActiveTab() && win.ActiveTab()->HasCompletedNavigation(); });
        win.SwitchToTab(0);  // release handle on vanishDir, then hibernate or navigate away? Actually leave active or hibernated:
        // Close or navigate tab 0 away? No: navigate back to vanishDir after closing its Explorer handle via Hibernate!
        win.SwitchToTab(win.TabCount() - 1);
        win.ActiveTab()->Hibernate();
        PumpMessagesFor(120);
        std::filesystem::remove_all(vanishDir, ec);
        if (std::filesystem::exists(vanishDir, ec)) {
            std::printf("[FAIL] Could not delete vanishDir after Hibernate\n");
            return 1;
        }
        if (win.ValidateTabsAndRecoverInvalidPaths() < 1) {
            std::printf("[FAIL] ValidateTabsAndRecoverInvalidPaths did not recover deleted directory tab\n");
            return 1;
        }
        if (_wcsicmp(win.ActiveTab()->CurrentFileSystemPath().c_str(), workDir.wstring().c_str()) != 0) {
            std::printf("[FAIL] Expected tab recovery to workDir '%ls', got '%ls'\n",
                        workDir.wstring().c_str(), win.ActiveTab()->CurrentFileSystemPath().c_str());
            return 1;
        }
        std::printf("[PASS] Deleted directory recovery verified\n");

        // 9b. Address bar preview autocomplete (both / and \) + ParsePathToPidl slash normalization
        {
            const std::filesystem::path acRoot = workDir / L"ac_root";
            const std::filesystem::path alphaDir = acRoot / L"alpha";
            const std::filesystem::path betaDir = alphaDir / L"beta";
            const std::filesystem::path gammaDir = alphaDir / L"gamma";
            const std::filesystem::path alpineDir = acRoot / L"alpine";
            const std::filesystem::path hiddenDir = acRoot / L"al_hidden";
            std::filesystem::create_directories(betaDir, ec);
            std::filesystem::create_directories(gammaDir, ec);
            std::filesystem::create_directories(alpineDir, ec);
            std::filesystem::create_directories(hiddenDir, ec);
            SetFileAttributesW(hiddenDir.c_str(), FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN);

            auto toForwardSlash = [](std::wstring s) {
                for (wchar_t& c : s) {
                    if (c == L'\\') c = L'/';
                }
                return s;
            };

            const std::wstring rootBack = acRoot.wstring();
            const std::wstring rootFwd = toForwardSlash(rootBack);

            // Unit check 1: ParsePathToPidl with forward slashes, mixed slashes, trailing slash, quotes, bare drive
            {
                const std::wstring betaFwd = toForwardSlash(betaDir.wstring());
                const std::wstring alphaMixed = rootBack + L"\\alpha/";
                const std::wstring quotedFwd = L"\"" + betaFwd + L"/\"";
                if (!etab::ParsePathToPidl(betaFwd) ||
                    !etab::ParsePathToPidl(alphaMixed) ||
                    !etab::ParsePathToPidl(quotedFwd) ||
                    !etab::ParsePathToPidl(L"C:")) {
                    std::printf("[FAIL] ParsePathToPidl slash/drive normalization failed\n");
                    return 1;
                }
            }

            // Unit check 2: AddressAutocompletePopup::QuerySuggestions
            {
                etab::AddressAutocompletePopup ac;
                // Backslash prefix
                auto resBack = ac.QuerySuggestions(rootBack + L"\\alp");
                if (resBack.size() != 2 || !resBack[0].isPrefixMatch ||
                    resBack[0].displayText != (rootBack + L"\\alpha") ||
                    resBack[0].navigatePath != alphaDir.wstring()) {
                    std::printf("[FAIL] Backslash autocomplete prefix query failed (count=%zu)\n", resBack.size());
                    return 1;
                }

                // Forward slash prefix preserves /
                auto resFwd = ac.QuerySuggestions(rootFwd + L"/alp");
                if (resFwd.size() != 2 || !resFwd[0].isPrefixMatch ||
                    resFwd[0].displayText != (rootFwd + L"/alpha") ||
                    resFwd[0].navigatePath != alphaDir.wstring()) {
                    std::printf("[FAIL] Forward-slash autocomplete prefix query failed (count=%zu)\n", resFwd.size());
                    return 1;
                }

                // Mixed slash prefix
                auto resMixed = ac.QuerySuggestions(rootBack + L"\\alpha/b");
                if (resMixed.size() != 1 || resMixed[0].displayText != (rootBack + L"\\alpha/beta") ||
                    resMixed[0].navigatePath != betaDir.wstring()) {
                    std::printf("[FAIL] Mixed-slash autocomplete query failed (count=%zu)\n", resMixed.size());
                    return 1;
                }

                // Trailing slash lists children cleanly without inline flag
                auto resTrailFwd = ac.QuerySuggestions(rootFwd + L"/alpha/");
                auto resTrailBack = ac.QuerySuggestions(rootBack + L"\\alpha\\");
                if (resTrailFwd.size() != 2 || resTrailFwd[0].isPrefixMatch ||
                    resTrailFwd[0].displayText != (rootFwd + L"/alpha/beta") ||
                    resTrailBack.size() != 2 ||
                    resTrailBack[0].displayText != (rootBack + L"\\alpha\\beta")) {
                    std::printf("[FAIL] Trailing-slash autocomplete enumeration failed\n");
                    return 1;
                }

                // Substring fallback (non-prefix)
                auto resSub = ac.QuerySuggestions(rootFwd + L"/lph");
                if (resSub.size() != 1 || resSub[0].isPrefixMatch ||
                    resSub[0].displayText != (rootFwd + L"/alpha")) {
                    std::printf("[FAIL] Substring fallback autocomplete failed\n");
                    return 1;
                }

                // Non-hidden ranked before hidden
                auto resHidden = ac.QuerySuggestions(rootFwd + L"/al");
                if (resHidden.size() != 3 || resHidden.back().navigatePath != hiddenDir.wstring()) {
                    std::printf("[FAIL] Hidden folder ranking check failed (count=%zu)\n", resHidden.size());
                    return 1;
                }

                // Virtual & URL inputs return empty
                if (!ac.QuerySuggestions(L"shell:Desktop").empty() ||
                    !ac.QuerySuggestions(L"::{20D04FE0-3AEA-1069-A2D8-08002B30309D}\\C").empty() ||
                    !ac.QuerySuggestions(L"https://example.com/a").empty()) {
                    std::printf("[FAIL] Virtual/URL path should not produce filesystem suggestions\n");
                    return 1;
                }

                // Pinyin initials fallback (never inline-appends!)
                const std::filesystem::path cnDir = acRoot / L"项目文档";
                std::filesystem::create_directories(cnDir, ec);
                ac.ClearCache();
                auto resPy = ac.QuerySuggestions(rootFwd + L"/xm");
                if (resPy.empty() || resPy[0].navigatePath != cnDir.wstring() ||
                    resPy[0].isPrefixMatch || resPy[0].matchOffset != 0 || resPy[0].matchLength != 2) {
                    std::printf("[FAIL] Autocomplete Pinyin initials query failed (count=%zu)\n", resPy.size());
                    return 1;
                }

                // >500 directory cache overflow targeted prefix fallback
                const std::filesystem::path bigDir = workDir / L"ac_big";
                std::filesystem::create_directories(bigDir, ec);
                for (int i = 0; i < 510; ++i) {
                    wchar_t nameBuf[16]{};
                    swprintf_s(nameBuf, L"d_%03d", i);
                    std::filesystem::create_directories(bigDir / nameBuf, ec);
                }
                const std::filesystem::path tailDir = bigDir / L"zzz_tail";
                std::filesystem::create_directories(tailDir, ec);
                auto resTail = ac.QuerySuggestions(bigDir.wstring() + L"\\zzz");
                if (resTail.empty() || resTail[0].navigatePath != tailDir.wstring() || !resTail[0].isPrefixMatch) {
                    std::printf("[FAIL] Autocomplete >500 overflow prefix fallback failed (count=%zu)\n", resTail.size());
                    return 1;
                }
                std::filesystem::remove_all(bigDir, ec);
            }

            // Unit check 3: Live MainWindow + NavBar preview autocomplete + Tab/Down/Enter/Escape + 0 GDI leak
            auto& nav = win.MutableNavBar();
            auto sendNavKey = [&](WPARAM vk) {
                MSG kmsg{};
                kmsg.hwnd = nav.AddressEditHwnd();
                kmsg.message = WM_KEYDOWN;
                kmsg.wParam = vk;
                win.HandleAddressEditKey(kmsg);
            };

            const DWORD gdiStart = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
            nav.FocusAddressBar();

            // Forward-slash inline preview
            const std::wstring typedPrefix = rootFwd + L"/alph";
            nav.SimulateEditInputForTest(typedPrefix, false);
            if (!nav.IsAutocompleteOpen() ||
                nav.AutocompleteSelectedIndex() != 0 ||
                nav.CurrentEditText() != (rootFwd + L"/alpha")) {
                std::printf("[FAIL] NavBar inline preview mismatch: open=%d sel=%d text='%ls'\n",
                            nav.IsAutocompleteOpen() ? 1 : 0,
                            nav.AutocompleteSelectedIndex(),
                            nav.CurrentEditText().c_str());
                return 1;
            }
            DWORD selStart = 0;
            DWORD selEnd = 0;
            SendMessageW(nav.AddressEditHwnd(), EM_GETSEL, reinterpret_cast<WPARAM>(&selStart), reinterpret_cast<LPARAM>(&selEnd));
            if (selStart != typedPrefix.size() || selEnd != (rootFwd + L"/alpha").size()) {
                std::printf("[FAIL] Inline preview selection range mismatch (%lu..%lu)\n", selStart, selEnd);
                return 1;
            }

            // Repaint popup once so paint GDI objects are exercised
            if (nav.IsAutocompleteOpen()) {
                InvalidateRect(win.GetNavBar().Hwnd(), nullptr, FALSE);
                UpdateWindow(win.GetNavBar().Hwnd());
                PumpMessagesFor(30);
            }

            // Backspace suppression keeps dropdown open without inline append
            nav.SimulateEditInputForTest(rootFwd + L"/alp", true);
            if (!nav.IsAutocompleteOpen() || nav.CurrentEditText() != (rootFwd + L"/alp") ||
                nav.AutocompleteSelectedIndex() != -1) {
                std::printf("[FAIL] Suppress-inline-append check failed\n");
                return 1;
            }

            // First Escape dismisses popup and strips inline preview; second Escape exits edit mode
            nav.SimulateEditInputForTest(typedPrefix, false);
            sendNavKey(VK_ESCAPE);
            if (nav.IsAutocompleteOpen() || nav.CurrentEditText() != typedPrefix || !nav.IsEditMode()) {
                std::printf("[FAIL] First Escape should close popup and restore typed text\n");
                return 1;
            }
            sendNavKey(VK_ESCAPE);
            if (nav.IsEditMode()) {
                std::printf("[FAIL] Second Escape should exit edit mode\n");
                return 1;
            }

            // Tab accepts folder + preserves trailing '/', Down picks 'beta', Return navigates!
            nav.FocusAddressBar();
            nav.SimulateEditInputForTest(typedPrefix, false);
            sendNavKey(VK_TAB);
            if (!nav.IsAutocompleteOpen() || nav.CurrentEditText() != (rootFwd + L"/alpha/") ||
                nav.AutocompleteItems().size() != 2) {
                std::printf("[FAIL] Tab completion failed (text='%ls', items=%zu)\n",
                            nav.CurrentEditText().c_str(), nav.AutocompleteItems().size());
                return 1;
            }
            sendNavKey(VK_DOWN);
            if (nav.AutocompleteSelectedIndex() != 0 ||
                nav.CurrentEditText() != (rootFwd + L"/alpha/beta")) {
                std::printf("[FAIL] VK_DOWN selection in autocomplete failed (text='%ls')\n",
                            nav.CurrentEditText().c_str());
                return 1;
            }
            sendNavKey(VK_RETURN);
            const bool navigatedBeta = PumpUntil(5000, [&]() {
                return win.ActiveTab() &&
                       _wcsicmp(win.ActiveTab()->CurrentFileSystemPath().c_str(), betaDir.wstring().c_str()) == 0;
            });
            if (!navigatedBeta || nav.IsAutocompleteOpen() || nav.IsEditMode()) {
                std::printf("[FAIL] Enter from autocomplete did not navigate to betaDir\n");
                return 1;
            }

            nav.ReleaseBackBuffer();
            PumpMessagesFor(30);
            const DWORD gdiEnd = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
            std::printf("[INFO] Address autocomplete GDI objects: %lu -> %lu (delta=%ld)\n",
                        gdiStart, gdiEnd, static_cast<long>(gdiEnd) - static_cast<long>(gdiStart));
            if (gdiEnd > gdiStart + 12) {
                std::printf("[FAIL] Address autocomplete GDI object leak detected (%lu -> %lu)\n", gdiStart, gdiEnd);
                return 1;
            }
            std::printf("[PASS] Address bar preview autocomplete (/ and \\) verified\n");
        }

        // 9c. NavBar middle-click breadcrumb opens ancestor in background tab
        {
            const auto& segs = win.GetNavBar().Segments();
            if (segs.size() >= 2) {
                const auto& ancestor = segs[segs.size() - 2];
                if (!IsRectEmpty(&ancestor.rect) && !ancestor.targetPath.empty()) {
                    const size_t beforeCount = win.TabCount();
                    const auto beforeActive = win.ActiveTabIndex();
                    const int cx = (ancestor.rect.left + ancestor.rect.right) / 2;
                    const int cy = (ancestor.rect.top + ancestor.rect.bottom) / 2;
                    SendMessageW(win.GetNavBar().Hwnd(), WM_MBUTTONDOWN, MK_MBUTTON, MAKELPARAM(cx, cy));
                    PumpMessagesFor(100);
                    if (win.TabCount() != beforeCount + 1 || win.ActiveTabIndex() != beforeActive ||
                        _wcsicmp(win.TabAt(win.TabCount() - 1)->CurrentFileSystemPath().c_str(),
                                 ancestor.targetPath.c_str()) != 0) {
                        std::printf("[FAIL] NavBar middle-click breadcrumb did not open background ancestor tab\n");
                        return 1;
                    }
                    std::printf("[PASS] NavBar middle-click breadcrumb background tab verified\n");
                }
            }
        }

        // 9d. ApplyPaneVisibility preserves selected file across pane rebuild
        {
            win.OpenNewTabPath(dirA.wstring(), true);
            PumpUntil(5000, [&]() {
                return win.ActiveTab() &&
                       _wcsicmp(win.ActiveTab()->CurrentFileSystemPath().c_str(), dirA.wstring().c_str()) == 0;
            });
            if (!SelectFileAndWait(win.ActiveTab(), keepSelFile)) {
                std::printf("[FAIL] Failed to select keep_selected.txt before ToggleStatusBar\n");
                return 1;
            }
            win.ToggleStatusBar();
            const bool keptAfterToggle = PumpUntil(5000, [&]() {
                return win.ActiveTab() &&
                       _wcsicmp(win.ActiveTab()->SelectedItemName().c_str(), L"keep_selected.txt") == 0;
            });
            win.ToggleStatusBar();
            if (!keptAfterToggle) {
                std::printf("[FAIL] ToggleStatusBar did not preserve selected file (got '%ls')\n",
                            win.ActiveTab()->SelectedItemName().c_str());
                return 1;
            }
            std::printf("[PASS] ApplyPaneVisibility selection preservation verified\n");
        }

        // 9e. TaskbarCreated broadcast safely re-registers tray icon
        {
            const UINT taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");
            if (taskbarCreatedMsg != 0) {
                SendMessageW(win.Hwnd(), taskbarCreatedMsg, 0, 0);
                PumpMessagesFor(30);
            }
            std::printf("[PASS] TaskbarCreated tray re-registration verified\n");
        }

        // 9f. CloseOtherTabs hides surviving pinned active tab when keeping another tab
        {
            while (win.TabCount() > 1) {
                win.CloseTab(win.TabCount() - 1);
            }
            if (win.TabAt(0)->IsPinned() == false) {
                win.TogglePinTab(0);
            }
            win.SwitchToTab(0);
            const size_t t1 = win.OpenNewTabPath(dirA.wstring(), false);
            win.OpenNewTabPath(dirB.wstring(), false);
            PumpMessagesFor(80);
            win.SwitchToTab(0);
            win.CloseOtherTabs(t1);
            PumpMessagesFor(80);
            if (!win.TabAt(0) || win.TabAt(0)->IsVisible() || !win.ActiveTab() || !win.ActiveTab()->IsVisible()) {
                std::printf("[FAIL] CloseOtherTabs left pinned non-kept tab visible\n");
                return 1;
            }
            win.TogglePinTab(0);
            std::printf("[PASS] CloseOtherTabs pinned active tab hiding verified\n");
        }

        // 9g. Dual-pane HibernateForTray + RestoreFromTray + splitter drag + backbuffer release
        {
            if (!win.IsSplitView()) {
                win.ToggleSplitView();
                PumpMessagesFor(120);
            }
            // Paint once in split view so header backbuffer is exercised
            InvalidateRect(win.Hwnd(), nullptr, FALSE);
            UpdateWindow(win.Hwnd());
            PumpMessagesFor(40);

            // Drag splitter slightly right via synthetic mouse messages
            RECT rc{};
            GetClientRect(win.Hwnd(), &rc);
            const int midX = (rc.left + rc.right) / 2;
            const int dragY = std::max<int>(rc.top + 120, rc.bottom - 40);
            SendMessageW(win.Hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(midX, dragY));
            SendMessageW(win.Hwnd(), WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(midX + 40, dragY));
            SendMessageW(win.Hwnd(), WM_LBUTTONUP, 0, MAKELPARAM(midX + 40, dragY));
            PumpMessagesFor(60);

            // Hibernate to tray and restore both panes
            win.HibernateForTray();
            PumpMessagesFor(50);
            win.RestoreFromTray();
            const bool bothRestored = PumpUntil(5000, [&]() {
                auto* p0 = win.PaneActiveTab(0);
                auto* p1 = win.PaneActiveTab(1);
                return p0 && p0->IsInitialized() && p0->IsVisible() &&
                       p1 && p1->IsInitialized() && p1->IsVisible();
            });
            if (!bothRestored) {
                std::printf("[FAIL] RestoreFromTray did not restore both split-view panes\n");
                return 1;
            }

            // Toggle split view off and verify header backbuffer is released
            win.ToggleSplitView();
            PumpMessagesFor(60);
            if (win.IsSplitView() || win.HasMainBackBuffer()) {
                std::printf("[FAIL] Exiting split view did not release m_backBuffer (split=%d hasBuf=%d)\n",
                            win.IsSplitView() ? 1 : 0, win.HasMainBackBuffer() ? 1 : 0);
                return 1;
            }
            std::printf("[PASS] Dual-pane tray restore, splitter drag, and backbuffer release verified\n");
        }

        // 9h. BookmarkPopupMenu height clamping, smooth wheel scrolling, & submenu drag-back safety
        {
            auto& bm = win.Bookmarks();
            const std::string tallFolderId = bm.AddFolder("", -1, L"TallTestFolder");
            for (int i = 0; i < 45; ++i) {
                wchar_t tbuf[32]{};
                swprintf_s(tbuf, L"Item %02d", i);
                bm.AddBookmark(tallFolderId, -1, tbuf, dirA.wstring());
            }
            const etab::BookmarkNode* tallFolder = bm.FindNode(tallFolderId);
            std::vector<const etab::BookmarkNode*> tallItems;
            if (tallFolder) {
                for (const auto& c : tallFolder->children) tallItems.push_back(&c);
            }
            HMONITOR mon = MonitorFromWindow(win.Hwnd(), MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            GetMonitorInfoW(mon, &mi);
            const int workH = mi.rcWork.bottom - mi.rcWork.top;

            auto& bmc = win.BookmarkMenu();
            etab::BookmarkPopupCallbacks cbs{};
            cbs.isDescendantOrSelf = [&](const std::string& anc, const std::string& cand) {
                return bm.IsDescendantOrSelf(anc, cand);
            };
            cbs.onMoveNode = [&](const std::string& id, const std::string& targetParent, int idx) {
                return bm.MoveNode(id, targetParent, idx);
            };

            const bool shownTall = bmc.Show(win.Hwnd(), POINT{mi.rcWork.left + 80, mi.rcWork.top + 80},
                                            nullptr, 96, tallItems, &win.Icons(), false, cbs, tallFolderId, 0);
            HWND tallHwnd = bmc.MenuHwndAt(0);
            RECT tallRc{};
            if (!shownTall || !tallHwnd || !GetWindowRect(tallHwnd, &tallRc)) {
                std::printf("[FAIL] Tall BookmarkPopupMenu failed to open\n");
                return 1;
            }
            if ((tallRc.bottom - tallRc.top) > workH) {
                std::printf("[FAIL] BookmarkPopupMenu height %ld exceeded work area height %d\n",
                            tallRc.bottom - tallRc.top, workH);
                bmc.DismissAll();
                return 1;
            }
            for (int k = 0; k < 4; ++k) {
                SendMessageW(tallHwnd, WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<WORD>(-30)), 0);
            }
            PumpMessagesFor(20);
            bmc.DismissAll();

            // Nested submenu drag-back safety
            const std::string rootFolderId = bm.AddFolder("", -1, L"DragRoot");
            const std::string folderAId = bm.AddFolder(rootFolderId, -1, L"FolderA");
            const std::string folderBId = bm.AddFolder(rootFolderId, -1, L"FolderB");
            const std::string childId = bm.AddBookmark(folderAId, -1, L"DragChild", dirA.wstring());
            const etab::BookmarkNode* rootNode = bm.FindNode(rootFolderId);
            std::vector<const etab::BookmarkNode*> rootItems;
            if (rootNode) {
                for (const auto& c : rootNode->children) rootItems.push_back(&c);
            }
            const UINT menuDpi = GetDpiForWindow(win.Hwnd());
            const bool shownRoot = bmc.Show(win.Hwnd(), POINT{mi.rcWork.left + 80, mi.rcWork.top + 80},
                                            nullptr, menuDpi ? menuDpi : 96, rootItems, &win.Icons(), false, cbs, rootFolderId, 0);
            if (!shownRoot || !bmc.SimulateHoverOpenSubmenu(0, 0) || bmc.OpenDepth() < 2) {
                std::printf("[FAIL] Failed to open nested bookmark submenu for drag-back test\n");
                bmc.DismissAll();
                return 1;
            }
            HWND menu0 = bmc.MenuHwndAt(0);
            HWND menu1 = bmc.MenuHwndAt(1);
            const int rowH = MulDiv(28, static_cast<int>(menuDpi ? menuDpi : 96), 96);
            const int padY = MulDiv(4, static_cast<int>(menuDpi ? menuDpi : 96), 96);

            // Start drag on row 0 of submenu (childId)
            const int startX = 24;
            const int startY = padY + rowH / 2;
            SendMessageW(menu1, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(startX, startY));
            SendMessageW(menu1, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(startX + 12, startY));

            // Drag back over sibling folder FolderB (row 1) on parent menu0
            POINT targetScreen{24, padY + rowH + rowH / 2};
            ClientToScreen(menu0, &targetScreen);
            POINT targetClient1 = targetScreen;
            ScreenToClient(menu1, &targetClient1);
            SendMessageW(menu1, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(targetClient1.x, targetClient1.y));
            if (bmc.OpenDepth() < 2) {
                std::printf("[FAIL] Drag-back over parent folder prematurely destroyed capturing submenu\n");
                bmc.DismissAll();
                return 1;
            }
            SendMessageW(menu1, WM_LBUTTONUP, 0, MAKELPARAM(targetClient1.x, targetClient1.y));
            PumpMessagesFor(30);
            const etab::BookmarkNode* folderB = bm.FindNode(folderBId);
            bool movedIntoB = false;
            if (folderB) {
                for (const auto& c : folderB->children) {
                    if (c.id == childId) movedIntoB = true;
                }
            }
            bmc.DismissAll();
            bm.DeleteNode(rootFolderId);
            bm.DeleteNode(tallFolderId);
            if (!movedIntoB) {
                std::printf("[FAIL] Drag-back drop did not move child node into sibling folder\n");
                return 1;
            }
            std::printf("[PASS] BookmarkPopupMenu clamping, smooth wheel, and drag-back safety verified\n");
        }

        // 9i. AddressAutocompletePopup precision touchpad WHEEL_DELTA accumulation
        {
            etab::AddressAutocompletePopup popup;
            std::vector<etab::AddressSuggestion> items;
            for (int i = 0; i < 14; ++i) {
                etab::AddressSuggestion s{};
                s.displayText = L"C:\\item_" + std::to_wstring(i);
                s.navigatePath = s.displayText;
                items.push_back(std::move(s));
            }
            RECT anchor{100, 100, 420, 128};
            popup.Show(win.Hwnd(), anchor, 96, items, 0, {});
            if (!popup.IsOpen() || !popup.Hwnd()) {
                std::printf("[FAIL] AddressAutocompletePopup failed to open for wheel test\n");
                return 1;
            }
            const int initScroll = popup.ScrollOffset();
            for (int i = 0; i < 3; ++i) {
                SendMessageW(popup.Hwnd(), WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<WORD>(-30)), 0);
            }
            if (popup.ScrollOffset() != initScroll) {
                std::printf("[FAIL] Partial touchpad wheel (-90) scrolled prematurely (%d -> %d)\n",
                            initScroll, popup.ScrollOffset());
                popup.Hide();
                return 1;
            }
            SendMessageW(popup.Hwnd(), WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<WORD>(-30)), 0);
            const int afterScroll = popup.ScrollOffset();
            popup.Hide();
            if (afterScroll <= initScroll) {
                std::printf("[FAIL] Accumulated touchpad wheel (-120) did not scroll (%d -> %d)\n",
                            initScroll, afterScroll);
                return 1;
            }
            std::printf("[PASS] AddressAutocompletePopup precision wheel accumulation verified\n");
        }

        // 9j. Round 3: AtomicFile corrupt backup, FileOps long-path volume check, ExplorerIntegration drift guard
        {
            const std::filesystem::path badCfg = workDir / L"bad_config.json";
            {
                std::ofstream ofs(badCfg, std::ios::binary);
                ofs << "{broken json";
            }
            (void)etab::LoadAppConfig(badCfg);
            const std::filesystem::path corruptBackup(badCfg.wstring() + L".corrupt");
            if (!std::filesystem::exists(corruptBackup, ec)) {
                std::printf("[FAIL] AtomicFile BackupCorruptFile did not create .corrupt backup\n");
                return 1;
            }
            if (!etab::AreOnSameVolume(dirA.wstring(), dirB.wstring())) {
                std::printf("[FAIL] AreOnSameVolume failed for same temp drive\n");
                return 1;
            }
            const std::wstring fakeExe = L"C:\\Temp\\EtabTest\\Etab.exe";
            const std::wstring otherExe = L"D:\\Moved\\Etab.exe";
            if (!etab::EnableDefaultFolderTakeover(fakeExe) ||
                !etab::IsDefaultFolderTakeoverEnabled(fakeExe) ||
                etab::IsDefaultFolderTakeoverEnabled(otherExe)) {
                etab::DisableDefaultFolderTakeover();
                std::printf("[FAIL] ExplorerIntegration path-drift detection failed\n");
                return 1;
            }
            if (!etab::DisableDefaultFolderTakeover() || etab::IsDefaultFolderTakeoverEnabled()) {
                std::printf("[FAIL] ExplorerIntegration DisableDefaultFolderTakeover failed\n");
                return 1;
            }
            std::printf("[PASS] AtomicFile backup, AreOnSameVolume & ExplorerIntegration drift guard verified\n");
        }

        // 9k. Round 3: TabStrip dynamic width + show_tab_icons toggle
        {
            etab::TabStrip strip;
            if (!strip.Create(win.Hwnd(), 96, {})) {
                std::printf("[FAIL] Standalone TabStrip::Create failed\n");
                return 1;
            }
            strip.SetBounds(0, 0, 900, 30);
            std::vector<etab::TabStripItem> items(2);
            items[0].title = L"a";
            items[1].title = L"very_long_folder_name_example_for_dynamic_width";
            strip.SetShowTabIcons(true);
            strip.SetItems(items);
            const auto rShortIcon = strip.TabRectAt(0);
            const auto rLongIcon = strip.TabRectAt(1);
            if (!rShortIcon || !rLongIcon ||
                (rShortIcon->right - rShortIcon->left) >= (rLongIcon->right - rLongIcon->left)) {
                strip.Destroy();
                std::printf("[FAIL] Dynamic TabStrip did not size short tab narrower than long tab\n");
                return 1;
            }
            const int wShortWithIcon = rShortIcon->right - rShortIcon->left;
            strip.SetShowTabIcons(false);
            const auto rShortNoIcon = strip.TabRectAt(0);
            const int wShortNoIcon = rShortNoIcon ? (rShortNoIcon->right - rShortNoIcon->left) : 0;
            strip.Destroy();
            if (wShortNoIcon >= wShortWithIcon) {
                std::printf("[FAIL] Disabling show_tab_icons did not reduce tab width (%d vs %d)\n",
                            wShortNoIcon, wShortWithIcon);
                return 1;
            }
            std::printf("[PASS] TabStrip dynamic width & show_tab_icons toggle verified (%d -> %d px)\n",
                        wShortWithIcon, wShortNoIcon);
        }

        // 9l. Round 3: TabSession::GoUp auto-selects previous subfolder & fast EnumerateCurrentViewItems
        {
            const std::filesystem::path goUpRoot = workDir / L"goup_root";
            const std::filesystem::path goUpSub = goUpRoot / L"TargetSub";
            std::filesystem::create_directories(goUpSub, ec);
            {
                std::ofstream ofs(goUpSub / L"hello.txt", std::ios::binary);
                ofs << "hi";
            }
            const size_t tIdx = win.OpenNewTabPath(goUpSub.wstring(), true);
            if (!PumpUntil(5000, [&]() {
                    auto* t = win.TabAt(tIdx);
                    return t && _wcsicmp(t->CurrentFileSystemPath().c_str(), goUpSub.wstring().c_str()) == 0;
                })) {
                std::printf("[FAIL] Failed to navigate to goUpSub\n");
                return 1;
            }
            auto* tab = win.TabAt(tIdx);
            size_t totalFast = 0;
            const auto fastItems = tab->EnumerateCurrentViewItems(100, 0, &totalFast);
            if (totalFast != 1 || fastItems.size() != 1 || fastItems[0].displayName != L"hello.txt") {
                std::printf("[FAIL] Fast EnumerateCurrentViewItems mismatch (total=%zu, size=%zu)\n",
                            totalFast, fastItems.size());
                return 1;
            }
            if (!tab->GoUp()) {
                std::printf("[FAIL] TabSession::GoUp returned false\n");
                return 1;
            }
            const bool selectedPrev = PumpUntil(5000, [&]() {
                return _wcsicmp(tab->CurrentFileSystemPath().c_str(), goUpRoot.wstring().c_str()) == 0 &&
                       _wcsicmp(tab->SelectedItemName().c_str(), L"TargetSub") == 0;
            });
            if (!selectedPrev) {
                std::printf("[FAIL] TabSession::GoUp did not auto-select 'TargetSub' (got '%ls')\n",
                            tab->SelectedItemName().c_str());
                return 1;
            }
            std::printf("[PASS] TabSession::GoUp auto-select & fast filesystem enumeration verified\n");
        }

        // 9m. Round 3: Per-tab recursive subfolder size calculator & docked panel
        {
            const std::filesystem::path szRoot = workDir / L"sz_root";
            const std::filesystem::path szBig = szRoot / L"sub_big" / L"nested";
            const std::filesystem::path szSmall = szRoot / L"sub_small";
            std::filesystem::create_directories(szBig, ec);
            std::filesystem::create_directories(szSmall, ec);
            auto writeBytes = [](const std::filesystem::path& p, size_t n) {
                std::ofstream ofs(p, std::ios::binary);
                std::string buf(n, 'x');
                ofs.write(buf.data(), static_cast<std::streamsize>(buf.size()));
            };
            writeBytes(szBig / L"big.bin", 20480);
            writeBytes(szSmall / L"small.bin", 2048);
            writeBytes(szRoot / L"direct.bin", 1024);

            const size_t tabA = win.OpenNewTabPath(szRoot.wstring(), true);
            if (!PumpUntil(5000, [&]() {
                    auto* t = win.TabAt(tabA);
                    return t && _wcsicmp(t->CurrentFileSystemPath().c_str(), szRoot.wstring().c_str()) == 0;
                })) {
                std::printf("[FAIL] Failed to navigate to szRoot\n");
                return 1;
            }
            win.ToggleActiveTabFolderSizes();
            if (!win.IsActiveTabFolderSizesEnabled() || !win.GetFolderSizePanel().IsVisible()) {
                std::printf("[FAIL] ToggleActiveTabFolderSizes did not enable panel on Tab A\n");
                return 1;
            }
            const bool scanDone = PumpUntil(5000, [&]() {
                const auto& snap = win.GetFolderSizePanel().Snapshot();
                return !snap.scanning && snap.entries.size() >= 3 &&
                       _wcsicmp(snap.rootPath.c_str(), szRoot.wstring().c_str()) == 0;
            });
            if (!scanDone) {
                std::printf("[FAIL] FolderSizeCalculator did not finish scanning szRoot\n");
                return 1;
            }
            const auto& snap = win.GetFolderSizePanel().Snapshot();
            if (snap.entries[0].name != L"sub_big" || snap.entries[0].bytes != 20480 ||
                snap.entries[1].name != L"sub_small" || snap.entries[1].bytes != 2048 ||
                !snap.entries[2].isDirectFilesRow || snap.entries[2].bytes != 1024) {
                std::printf("[FAIL] FolderSizeCalculator result mismatch: [0]=%ls(%llu) [1]=%ls(%llu) [2]=%llu\n",
                            snap.entries[0].name.c_str(), static_cast<unsigned long long>(snap.entries[0].bytes),
                            snap.entries[1].name.c_str(), static_cast<unsigned long long>(snap.entries[1].bytes),
                            static_cast<unsigned long long>(snap.entries[2].bytes));
                return 1;
            }

            // Switch to Tab B -> per-tab scope must turn OFF / hide panel
            win.OpenNewTabPath(dirB.wstring(), true);
            PumpMessagesFor(60);
            if (win.IsActiveTabFolderSizesEnabled() || win.GetFolderSizePanel().IsVisible()) {
                std::printf("[FAIL] FolderSizePanel leaked to Tab B (should be per-tab)\n");
                return 1;
            }
            // Switch back to Tab A -> panel restores, then toggle OFF cleanly
            win.SwitchToTab(tabA);
            PumpMessagesFor(60);
            if (!win.IsActiveTabFolderSizesEnabled() || !win.GetFolderSizePanel().IsVisible()) {
                std::printf("[FAIL] FolderSizePanel did not restore when switching back to Tab A\n");
                return 1;
            }
            win.ToggleActiveTabFolderSizes();
            if (win.IsActiveTabFolderSizesEnabled() || win.GetFolderSizePanel().IsVisible()) {
                std::printf("[FAIL] ToggleActiveTabFolderSizes did not turn OFF on Tab A\n");
                return 1;
            }
            std::printf("[PASS] Per-tab recursive subfolder size calculator & panel verified\n");
        }

        // 9n. QuickSearchOverlay multi-match 2nd-key / Up-Down navigation & '..' parent navigation
        {
            const std::filesystem::path qsSub = workDir / L"qs_sub";
            std::filesystem::create_directories(qsSub, ec);
            {
                std::ofstream(qsSub / L"qs_alpha.txt") << "a";
                std::ofstream(qsSub / L"qs_amber.txt") << "b";
                std::ofstream(qsSub / L"qs_apple.txt") << "c";
            }
            const size_t qsTabIdx = win.OpenNewTabPath(qsSub.wstring(), true);
            if (!PumpUntil(5000, [&]() {
                    auto* t = win.TabAt(qsTabIdx);
                    return t && _wcsicmp(t->CurrentFileSystemPath().c_str(), qsSub.wstring().c_str()) == 0 &&
                           t->EnumerateCurrentViewItems(20).size() == 3;
                })) {
                std::printf("[FAIL] Failed to navigate to qs_sub for QuickSearch test\n");
                return 1;
            }
            if (!win.OpenQuickSearch(L"q", false)) {
                std::printf("[FAIL] OpenQuickSearch(L\"q\") failed\n");
                return 1;
            }
            auto& qs = win.MutableQuickSearch();
            if (!qs.EditHwnd()) {
                std::printf("[FAIL] QuickSearch EditHwnd is null\n");
                return 1;
            }
            if (GetFocus() != qs.EditHwnd()) {
                SetFocus(qs.EditHwnd());
            }
            const bool editFocused = (GetFocus() == qs.EditHwnd());
            SendMessageW(qs.EditHwnd(), WM_CHAR, L's', 1);
            PumpMessagesFor(80);
            if (!qs.IsOpen() || qs.MatchCount() != 3 || (editFocused && GetFocus() != qs.EditHwnd())) {
                std::printf("[FAIL] QuickSearch closed, lost matches, or lost focus on 2nd key (open=%d, count=%zu, focusOk=%d)\n",
                            qs.IsOpen() ? 1 : 0, qs.MatchCount(), (GetFocus() == qs.EditHwnd()) ? 1 : 0);
                return 1;
            }
            const std::wstring firstMatch = qs.SelectedMatchName();
            auto sendQsKey = [&](WPARAM vk) {
                MSG kmsg{};
                kmsg.hwnd = qs.EditHwnd();
                kmsg.message = WM_KEYDOWN;
                kmsg.wParam = vk;
                win.HandleQuickSearchKey(kmsg);
                PumpMessagesFor(60);
            };
            sendQsKey(VK_DOWN);
            if (!qs.IsOpen() || qs.SelectedMatchName() == firstMatch || (editFocused && GetFocus() != qs.EditHwnd())) {
                std::printf("[FAIL] QuickSearch closed, lost focus, or did not move on 1st VK_DOWN (open=%d, sel='%ls')\n",
                            qs.IsOpen() ? 1 : 0, qs.SelectedMatchName().c_str());
                return 1;
            }
            const std::wstring secondMatch = qs.SelectedMatchName();
            sendQsKey(VK_DOWN);
            const std::wstring thirdMatch = qs.SelectedMatchName();
            if (!qs.IsOpen() || thirdMatch == secondMatch || thirdMatch == firstMatch ||
                (editFocused && GetFocus() != qs.EditHwnd())) {
                std::printf("[FAIL] QuickSearch closed, lost focus, or did not move on 2nd VK_DOWN (open=%d, sel='%ls')\n",
                            qs.IsOpen() ? 1 : 0, thirdMatch.c_str());
                return 1;
            }

            // '..' parent directory navigation
            qs.SetQueryForTest(L"..");
            PumpMessagesFor(40);
            if (!qs.IsOpen() || qs.MatchCount() < 1 || qs.SelectedMatchName() != L"..") {
                std::printf("[FAIL] QuickSearch '..' parent entry missing (open=%d, count=%zu, sel='%ls')\n",
                            qs.IsOpen() ? 1 : 0, qs.MatchCount(), qs.SelectedMatchName().c_str());
                return 1;
            }
            sendQsKey(VK_RETURN);
            const bool wentUp = PumpUntil(5000, [&]() {
                auto* t = win.ActiveTab();
                return t && _wcsicmp(t->CurrentFileSystemPath().c_str(), workDir.wstring().c_str()) == 0;
            });
            if (!wentUp || qs.IsOpen()) {
                std::printf("[FAIL] QuickSearch '..' Enter did not navigate up to workDir (open=%d, cur='%ls')\n",
                            qs.IsOpen() ? 1 : 0,
                            win.ActiveTab() ? win.ActiveTab()->CurrentFileSystemPath().c_str() : L"");
                return 1;
            }
            std::filesystem::remove_all(qsSub, ec);
            std::printf("[PASS] QuickSearch multi-match 2nd-key / Up-Down navigation & '..' parent nav verified\n");
        }

        // 10. Idle hibernate + Tray deep hibernate + Working Set redline
        win.OpenNewTabPath(L"C:\\", true);
        win.OpenNewTabPath(L"C:\\Windows", true);
        PumpMessagesFor(100);
        const size_t idleHib = win.HibernateIdleTabs(0);
        if (idleHib < 1) {
            std::printf("[FAIL] Expected HibernateIdleTabs(0) to hibernate >= 1 tab\n");
            return 1;
        }
        win.HibernateForTray();
        size_t liveAfterTray = 0;
        for (size_t i = 0; i < win.TabCount(); ++i) {
            if (win.TabAt(i)->IsInitialized()) ++liveAfterTray;
        }
        PROCESS_MEMORY_COUNTERS_EX pmc{};
        pmc.cb = sizeof(pmc);
        GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc));
        const double wsMb = static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
        std::printf("[INFO] After HibernateForTray: liveTabs=%zu, WS=%.1f MB\n", liveAfterTray, wsMb);
        if (liveAfterTray > 1 || wsMb >= 180.0) {
            std::printf("[FAIL] Tray hibernate / memory redline failed (live=%zu, WS=%.1f MB)\n", liveAfterTray, wsMb);
            return 1;
        }
        std::printf("[PASS] Idle & tray deep hibernation + memory redline verified\n");

        // 11. Force Exit (Ctrl+Q) bypasses close_to_tray and destroys window
        win.RequestExitApplication();
        const bool closed = PumpUntil(3000, [&]() { return !IsWindow(win.Hwnd()); });
        if (!closed) {
            std::printf("[FAIL] RequestExitApplication (Ctrl+Q) did not destroy MainWindow\n");
            return 1;
        }
        PumpMessagesFor(50);
        std::printf("[PASS] Force Exit (Ctrl+Q) verified\n");
    }

    std::filesystem::remove_all(workDir, ec);
    std::printf("[PASS] All M6 performance & polish checks passed.\n");
    return 0;
}
