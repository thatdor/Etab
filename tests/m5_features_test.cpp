#include "app/AppConfig.h"
#include "app/I18n.h"
#include "app/SessionStore.h"
#include "app/TextUtils.h"
#include "integration/ExplorerIntegration.h"
#include "ipc/IpcServer.h"
#include "search/EverythingClient.h"
#include "search/PinyinIndex.h"
#include "shell/FileOps.h"
#include "shell/IconCache.h"
#include "ui/MainWindow.h"
#include "ui/Theme.h"

#include <windows.h>
#include <commctrl.h>
#include <ole2.h>

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <thread>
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

int CountTopLevelVisibleWindowsForCurrentProcess() {
    struct EnumCtx {
        DWORD pid = GetCurrentProcessId();
        int count = 0;
    } ctx;
    EnumWindows(
        [](HWND hwnd, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<EnumCtx*>(lp);
            DWORD winPid = 0;
            GetWindowThreadProcessId(hwnd, &winPid);
            if (winPid == c->pid && IsWindowVisible(hwnd) && GetWindow(hwnd, GW_OWNER) == nullptr) {
                const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
                if ((exStyle & WS_EX_TOOLWINDOW) == 0) ++c->count;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));
    return ctx.count;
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
    const std::filesystem::path workDir = tempRoot / (L"etab_m5_work_" + std::to_wstring(pid));
    std::filesystem::remove_all(workDir, ec);
    std::filesystem::create_directories(workDir, ec);

    // 1. PinyinIndex (Initials, Full Pinyin, Traditional Chinese, GBK/Level-2, Highlights)
    {
        const etab::PinyinText pt1 = etab::BuildPinyinText(L"气动图.png");
        if (pt1.initials.rfind(L"qdt", 0) != 0 || pt1.fullPinyin.find(L"qidongtu") == std::wstring::npos) {
            std::printf("[FAIL] PinyinIndex failed for 气动图.png: init='%ls' full='%ls'\n",
                        pt1.initials.c_str(), pt1.fullPinyin.c_str());
            return 1;
        }
        const etab::PinyinText ptTrad = etab::BuildPinyinText(L"氣動圖");
        if (ptTrad.initials != L"qdt" || ptTrad.fullPinyin != L"qidongtu") {
            std::printf("[FAIL] Traditional Chinese Pinyin failed: init='%ls' full='%ls'\n",
                        ptTrad.initials.c_str(), ptTrad.fullPinyin.c_str());
            return 1;
        }
        const etab::PinyinText ptGbk = etab::BuildPinyinText(L"睿智鑫");
        if (ptGbk.initials != L"rzx") {
            std::printf("[FAIL] Supplemental GBK Pinyin failed: init='%ls'\n", ptGbk.initials.c_str());
            return 1;
        }
        const auto mFull = etab::MatchWithHighlights(L"qidong", L"气动图.png", pt1, false);
        if (mFull.score <= 0 || mFull.highlightRanges.empty() ||
            mFull.highlightRanges[0].first != 0 || mFull.highlightRanges[0].second != 2) {
            std::printf("[FAIL] MatchWithHighlights range mismatch for full pinyin\n");
            return 1;
        }
        std::printf("[PASS] PinyinIndex (full pinyin, traditional, GBK, highlights) verified\n");
    }

    // 2. Theme & I18n
    {
        etab::SetAppLanguage(etab::AppLanguage::EnUs);
        if (!etab::IsEnglishUi() || wcscmp(etab::Tr(L"中文", L"English"), L"English") != 0) {
            std::printf("[FAIL] I18n EnUs check failed\n");
            return 1;
        }
        etab::SetAppLanguage(etab::AppLanguage::ZhCn);
        if (etab::IsEnglishUi() || wcscmp(etab::Tr(L"中文", L"English"), L"中文") != 0) {
            std::printf("[FAIL] I18n ZhCn check failed\n");
            return 1;
        }
        etab::SetAppLanguage(etab::AppLanguage::Auto);

        const auto& lightPal = etab::GetThemePalette();
        if (lightPal.barBg == lightPal.textPrimary) {
            std::printf("[FAIL] Theme light palette invalid\n");
            return 1;
        }
        std::printf("[PASS] I18n & Theme system verified\n");
    }

    // 3. AppConfig, SessionStore (alias/color/split_view), WorkspaceProfile roundtrip
    {
        etab::AppConfig cfg;
        cfg.language = etab::AppLanguage::EnUs;
        cfg.show_nav_pane = false;
        cfg.show_preview_pane = true;
        cfg.show_details_pane = true;
        cfg.close_to_tray = true;
        cfg.close_last_tab_behavior = etab::CloseLastTabBehavior::OpenDefaultTab;
        cfg.address_aliases.emplace_back(L"np", L"notepad.exe");
        const auto cfgPath = workDir / L"config.json";
        if (!etab::SaveAppConfigAtomic(cfgPath, cfg)) {
            std::printf("[FAIL] SaveAppConfigAtomic failed\n");
            return 1;
        }
        const auto loadedCfg = etab::LoadAppConfig(cfgPath);
        if (loadedCfg.language != etab::AppLanguage::EnUs ||
            loadedCfg.show_nav_pane != false ||
            loadedCfg.show_preview_pane != true ||
            loadedCfg.show_details_pane != true ||
            loadedCfg.close_to_tray != true ||
            loadedCfg.close_last_tab_behavior != etab::CloseLastTabBehavior::OpenDefaultTab ||
            loadedCfg.address_aliases.size() != 1 ||
            loadedCfg.address_aliases[0].first != L"np") {
            std::printf("[FAIL] Extended AppConfig roundtrip mismatch\n");
            return 1;
        }

        etab::SessionState ss;
        ss.split_view = true;
        ss.split_ratio = 0.65;
        ss.active_pane = 1;
        ss.tabs.push_back({L"C:\\", true, L"Root", true, RGB(0, 120, 212)});
        ss.right_tabs.push_back({L"C:\\Windows", false, L"Win", false, 0});
        const auto wsPath = workDir / L"workspaces.json";
        std::vector<etab::WorkspaceProfile> profiles{{L"Work", ss}};
        if (!etab::SaveWorkspacesAtomic(wsPath, profiles)) {
            std::printf("[FAIL] SaveWorkspacesAtomic failed\n");
            return 1;
        }
        const auto loadedWs = etab::LoadWorkspaces(wsPath);
        if (loadedWs.size() != 1 || loadedWs[0].name != L"Work" ||
            !loadedWs[0].session.split_view ||
            loadedWs[0].session.tabs[0].custom_title != L"Root" ||
            !loadedWs[0].session.tabs[0].has_color ||
            loadedWs[0].session.right_tabs.size() != 1) {
            std::printf("[FAIL] WorkspaceProfile roundtrip mismatch\n");
            return 1;
        }
        std::printf("[PASS] Extended AppConfig & WorkspaceProfile persistence verified\n");
    }

    // 4. IconCache LRU eviction cap
    {
        etab::IconCache cache;
        cache.SetMaxEntries(3);
        std::vector<std::filesystem::path> files;
        for (int i = 0; i < 6; ++i) {
            auto p = workDir / (L"icon_" + std::to_wstring(i) + L".txt");
            std::ofstream ofs(p);
            ofs << i;
            files.push_back(p);
        }
        for (const auto& f : files) {
            cache.GetIconOrRequest(f.wstring(), nullptr, 0);
        }
        Sleep(250);
        cache.FlushRetiredIcons();
        if (cache.CacheSize() > 3) {
            std::printf("[FAIL] IconCache LRU exceeded max entries (%zu > 3)\n", cache.CacheSize());
            return 1;
        }
        cache.Shutdown();
        std::printf("[PASS] IconCache LRU capacity limit verified\n");
    }

    // 5. IpcServer timeout safety (no UAF when handler finishes after client timeout)
    {
        HWND msgHwnd = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
        if (!msgHwnd) {
            std::printf("[FAIL] CreateWindowExW HWND_MESSAGE failed\n");
            return 1;
        }
        etab::IpcServer srv;
        const UINT kTestMsg = WM_APP + 99;
        srv.Start(
            msgHwnd,
            kTestMsg,
            false,
            [](const std::string&) -> std::string {
                Sleep(250);
                return R"({"ok":true})";
            },
            60 /* short 60ms dispatch timeout */);

        std::string pipeResp;
        std::thread caller([&]() {
            etab::IpcServer::SendCommandToPipe(srv.ProcessPipeName(), R"({"cmd":"ping"})", &pipeResp, 2000);
        });
        Sleep(120);  // Wait past 60ms timeout before dispatching on UI thread
        srv.ProcessPendingRequests();
        caller.join();
        srv.Stop();
        DestroyWindow(msgHwnd);
        if (pipeResp.find("timeout_or_stopped") == std::string::npos) {
            std::printf("[FAIL] Expected timeout_or_stopped from slow IPC handler, got '%s'\n", pipeResp.c_str());
            return 1;
        }
        std::printf("[PASS] IpcServer timeout UAF safety verified\n");
    }

    // 6. FileOps copy/move + RecursiveLocalSearch fallback
    {
        const auto srcDir = workDir / L"src";
        const auto dstDir = workDir / L"dst";
        std::filesystem::create_directories(srcDir, ec);
        std::filesystem::create_directories(dstDir, ec);
        const auto f1 = srcDir / L"alpha_test.txt";
        {
            std::ofstream ofs(f1);
            ofs << "hello";
        }
        if (!etab::TransferFilesToFolder(nullptr, {f1.wstring()}, dstDir.wstring(), false, true)) {
            std::printf("[FAIL] TransferFilesToFolder copy failed\n");
            return 1;
        }
        if (!std::filesystem::exists(dstDir / L"alpha_test.txt", ec)) {
            std::printf("[FAIL] Copied file missing in destination\n");
            return 1;
        }
        if (!etab::TransferFilesToFolder(nullptr, {f1.wstring()}, dstDir.wstring(), true, true)) {
            // Note: moving onto existing file in silent mode may prompt/skip; test moving a fresh file f2
        }
        const auto f2 = srcDir / L"beta_move.txt";
        {
            std::ofstream ofs(f2);
            ofs << "move";
        }
        if (!etab::TransferFilesToFolder(nullptr, {f2.wstring()}, dstDir.wstring(), true, true) ||
            std::filesystem::exists(f2, ec) ||
            !std::filesystem::exists(dstDir / L"beta_move.txt", ec)) {
            std::printf("[FAIL] TransferFilesToFolder move failed\n");
            return 1;
        }

        std::atomic<bool> cancel{false};
        const auto localRes = etab::RecursiveLocalSearch(workDir.wstring(), L"beta", cancel, 20, 4);
        if (localRes.empty() || localRes[0].name != L"beta_move.txt") {
            std::printf("[FAIL] RecursiveLocalSearch fallback failed\n");
            return 1;
        }
        std::printf("[PASS] FileOps copy/move & RecursiveLocalSearch verified\n");
    }

    // 7. StartWithWindows HKCU Run roundtrip (restores clean state)
    {
        const bool wasEnabled = etab::IsStartWithWindowsEnabled();
        if (!wasEnabled) {
            if (!etab::EnableStartWithWindows(L"C:\\Dummy\\Etab.exe") || !etab::IsStartWithWindowsEnabled()) {
                std::printf("[FAIL] EnableStartWithWindows failed\n");
                return 1;
            }
            if (!etab::DisableStartWithWindows() || etab::IsStartWithWindowsEnabled()) {
                std::printf("[FAIL] DisableStartWithWindows failed\n");
                return 1;
            }
        }
        std::printf("[PASS] StartWithWindows HKCU Run roundtrip verified\n");
    }

    // 8. Live MainWindow: Dual Pane, Duplicate/Alias/Color, Workspaces, CommandPalette, Overflow, CloseLastTab
    {
        etab::AppConfig cfg;
        cfg.close_last_tab_behavior = etab::CloseLastTabBehavior::OpenDefaultTab;
        etab::MainWindow win(cfg, workDir);
        if (!win.Create(SW_SHOWNA, false)) {
            std::printf("[FAIL] MainWindow::Create failed\n");
            return 1;
        }

        win.OpenNewTabPath(L"C:\\", true);
        PumpUntil(5000, [&]() { return win.ActiveTab() && win.ActiveTab()->HasCompletedNavigation(); });

        // Duplicate, Alias, Color
        win.DuplicateTab(0);
        if (win.TabCount() != 2) {
            std::printf("[FAIL] DuplicateTab expected 2 tabs, got %zu\n", win.TabCount());
            return 1;
        }
        win.SetTabAlias(1, L"CustomAlias");
        win.SetTabColor(1, RGB(0, 120, 212));
        if (win.TabAt(1)->DisplayTitle() != L"CustomAlias" || !win.TabAt(1)->HasTabColor()) {
            std::printf("[FAIL] Tab alias/color check failed\n");
            return 1;
        }

        // Toggle Split View
        win.ToggleSplitView();
        if (!win.IsSplitView() || win.PaneTabCount(1) != 1) {
            std::printf("[FAIL] ToggleSplitView failed\n");
            return 1;
        }
        win.SetActivePane(1);
        win.OpenNewTabPath(L"C:\\Windows", true);
        PumpUntil(5000, [&]() { return win.ActiveTab() && win.ActiveTab()->HasCompletedNavigation(); });
        if (win.ActivePaneIndex() != 1 || win.PaneTabCount(1) != 2) {
            std::printf("[FAIL] Right pane tab operations failed\n");
            return 1;
        }

        // Shared leftmost NavPane in Dual Pane mode:
        // Right pane hides NavPane; left pane NavPane clicks keep pane 1 active and redirect navigation to pane 1.
        PumpUntil(2000, [&]() {
            return win.PaneActiveTab(0) && win.PaneActiveTab(0)->HasCompletedNavigation() &&
                   win.PaneActiveTab(1) && win.PaneActiveTab(1)->HasCompletedNavigation();
        });
        if (!win.PaneActiveTab(0)->IsNavPaneVisible() || win.PaneActiveTab(1)->IsNavPaneVisible()) {
            std::printf("[FAIL] Dual pane NavPane visibility mismatch (left=%d right=%d)\n",
                        win.PaneActiveTab(0)->IsNavPaneVisible() ? 1 : 0,
                        win.PaneActiveTab(1)->IsNavPaneVisible() ? 1 : 0);
            return 1;
        }
        if (!win.PaneActiveTab(1)->Site() || win.PaneActiveTab(1)->Site()->NavPaneAllowedCount() != 0) {
            std::printf("[FAIL] Right pane should never allow EP_NavPane\n");
            return 1;
        }
        HWND leftNavHwnd = nullptr;
        EnumChildWindows(
            win.PaneActiveTab(0)->ContainerHwnd(),
            [](HWND child, LPARAM lp) -> BOOL {
                wchar_t cls[64]{};
                if (GetClassNameW(child, cls, static_cast<int>(std::size(cls))) > 0 &&
                    (_wcsicmp(cls, L"SysTreeView32") == 0 ||
                     _wcsicmp(cls, L"NamespaceTreeControl") == 0 ||
                     _wcsicmp(cls, L"ProperTreeHost") == 0)) {
                    *reinterpret_cast<HWND*>(lp) = child;
                    return FALSE;
                }
                return TRUE;
            },
            reinterpret_cast<LPARAM>(&leftNavHwnd));
        if (!leftNavHwnd || !win.PaneActiveTab(0)->IsNavPaneHwnd(leftNavHwnd)) {
            std::printf("[FAIL] Could not find or identify left pane NavPane child HWND (%p)\n",
                        static_cast<void*>(leftNavHwnd));
            return 1;
        }
        win.OnMouseDownInWindow(leftNavHwnd);
        if (win.ActivePaneIndex() != 1) {
            std::printf("[FAIL] Clicking shared left NavPane switched active pane away from right pane\n");
            return 1;
        }
        {
            const etab::UniquePidl targetPidl = etab::ParsePathToPidl(workDir.wstring());
            if (!targetPidl) {
                std::printf("[FAIL] ParsePathToPidl failed for workDir\n");
                return 1;
            }
            const bool allowedLeft = win.PaneActiveTab(0)->OnNavigationPending(targetPidl.get());
            if (allowedLeft) {
                std::printf("[FAIL] Expected left pane OnNavigationPending from NavPane to cancel and redirect\n");
                return 1;
            }
            const std::wstring targetNorm = workDir.wstring();
            const bool redirected = PumpUntil(5000, [&]() {
                const auto* rightTab = win.PaneActiveTab(1);
                if (!rightTab) return false;
                const std::wstring cur = rightTab->CurrentFileSystemPath();
                return _wcsicmp(cur.c_str(), targetNorm.c_str()) == 0;
            });
            if (!redirected) {
                std::printf("[FAIL] Shared left NavPane navigation did not redirect to right pane (got '%ls')\n",
                            win.PaneActiveTab(1)->CurrentFileSystemPath().c_str());
                return 1;
            }
            const std::wstring leftPath = win.PaneActiveTab(0)->CurrentFileSystemPath();
            if (_wcsicmp(leftPath.c_str(), L"C:\\") != 0) {
                std::printf("[FAIL] Left pane unexpectedly navigated away from C:\\ (got '%ls')\n",
                            leftPath.c_str());
                return 1;
            }
        }
        std::printf("[PASS] Shared leftmost NavPane in Dual Pane verified\n");

        // Workspace save & switch
        win.SaveCurrentAsWorkspace(L"TestWS");
        win.ToggleSplitView();
        if (win.IsSplitView()) {
            std::printf("[FAIL] ToggleSplitView OFF failed\n");
            return 1;
        }
        if (!win.SwitchToWorkspace(L"TestWS") || !win.IsSplitView() || win.PaneTabCount(1) != 2) {
            std::printf("[FAIL] SwitchToWorkspace did not restore dual pane\n");
            return 1;
        }

        // Command Palette open + filter
        if (!win.OpenCommandPalette(false)) {
            std::printf("[FAIL] OpenCommandPalette failed\n");
            return 1;
        }
        win.MutableCommandPalette().SetQueryForTest(L"CustomAlias");
        if (win.MutableCommandPalette().SelectedTitle() != L"CustomAlias") {
            std::printf("[FAIL] CommandPalette jump filter failed (got '%ls')\n",
                        win.MutableCommandPalette().SelectedTitle().c_str());
            return 1;
        }
        win.MutableCommandPalette().SetQueryForTest(L">split");
        if (win.MutableCommandPalette().MatchCount() < 1) {
            std::printf("[FAIL] CommandPalette command mode filter failed\n");
            return 1;
        }
        win.MutableCommandPalette().Hide(false);

        // Single taskbar window invariant
        if (CountTopLevelVisibleWindowsForCurrentProcess() != 1) {
            std::printf("[FAIL] Expected exactly 1 top-level visible window\n");
            return 1;
        }

        // TabStrip overflow test (18 tabs)
        win.ToggleSplitView();  // back to single pane
        for (int i = 0; i < 16; ++i) {
            win.OpenNewTabPath(L"C:\\", i == 15);
        }
        PumpMessagesFor(100);
        if (!win.GetTabStrip().HasOverflow()) {
            std::printf("[FAIL] Expected TabStrip HasOverflow() == true with 18 tabs\n");
            return 1;
        }

        // CloseLastTabBehavior::OpenDefaultTab check
        while (win.TabCount() > 1) {
            win.CloseTab(win.TabCount() - 1);
        }
        win.CloseTab(0);
        if (win.TabCount() != 1 || !IsWindow(win.Hwnd())) {
            std::printf("[FAIL] CloseLastTabBehavior::OpenDefaultTab did not keep window open\n");
            return 1;
        }

        // Promoting right pane to left pane restores NavPane visibility
        win.ToggleSplitView();
        win.SetActivePane(0);
        win.CloseTab(0);
        if (win.IsSplitView() || !win.PaneActiveTab(0) || !win.PaneActiveTab(0)->IsNavPaneVisible()) {
            std::printf("[FAIL] Promoting right pane to left pane did not restore NavPane visibility\n");
            return 1;
        }

        win.DeleteWorkspace(L"TestWS");
        win.Destroy();
        PumpMessagesFor(100);
        std::printf("[PASS] MainWindow DualPane, Workspaces, CommandPalette, Overflow & CloseBehavior verified\n");
    }

    std::filesystem::remove_all(workDir, ec);
    std::printf("[PASS] All M5 feature checks passed.\n");
    return 0;
}
