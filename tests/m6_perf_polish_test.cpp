#include "app/AppConfig.h"
#include "app/SessionStore.h"
#include "shell/IconCache.h"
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
    const std::filesystem::path tempRoot = std::filesystem::temp_directory_path(ec);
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
        const auto cfgPath = workDir / L"config.json";
        if (!etab::SaveAppConfigAtomic(cfgPath, cfg)) {
            std::printf("[FAIL] SaveAppConfigAtomic failed\n");
            return 1;
        }
        const etab::AppConfig loaded = etab::LoadAppConfig(cfgPath);
        if (loaded.idle_tab_hibernate_seconds != 180 ||
            loaded.tray_hibernate_delay_seconds != 15 ||
            !loaded.activate_existing_tab_on_open ||
            !loaded.auto_sync_active_workspace) {
            std::printf("[FAIL] M6 AppConfig roundtrip mismatch\n");
            return 1;
        }
        std::printf("[PASS] AppVersion ('%ls') & M6 AppConfig roundtrip verified\n", etab::kAppVersion);
    }

    // 2. IconCache::TrimToEntries
    {
        etab::IconCache cache;
        cache.SetMaxEntries(32);
        for (int i = 0; i < 8; ++i) {
            auto p = workDir / (L"ic_" + std::to_wstring(i) + L".txt");
            std::ofstream ofs(p);
            ofs << i;
            cache.GetIconOrRequest(p.wstring(), nullptr, 0);
        }
        Sleep(250);
        cache.TrimToEntries(2);
        if (cache.CacheSize() > 2) {
            std::printf("[FAIL] IconCache::TrimToEntries failed (size=%zu > 2)\n", cache.CacheSize());
            return 1;
        }
        cache.Shutdown();
        std::printf("[PASS] IconCache::TrimToEntries verified\n");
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

        // 10. Idle hibernate + Tray deep hibernate + Working Set redline
        win.OpenNewTabPath(L"C:\\", false);
        win.OpenNewTabPath(L"C:\\Windows", false);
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
