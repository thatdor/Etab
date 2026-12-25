#include "app/AppConfig.h"
#include "app/TextUtils.h"
#include "input/AcceleratorRouter.h"
#include "shell/ExplorerSite.h"
#include "shell/PidlUtils.h"
#include "shell/TabSession.h"
#include "ui/MainWindow.h"

#include <windows.h>
#include <commctrl.h>
#include <ole2.h>
#include <shlobj.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace {

struct OleScope {
    HRESULT hr = E_FAIL;
    OleScope() : hr(OleInitialize(nullptr)) {}
    ~OleScope() {
        if (SUCCEEDED(hr)) {
            OleUninitialize();
        }
    }
};

void PumpMessagesFor(DWORD ms) {
    const ULONGLONG start = GetTickCount64();
    MSG msg{};
    while (GetTickCount64() - start < ms) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                return;
            }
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
            if (msg.message == WM_QUIT) {
                return pred();
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (pred()) {
            return true;
        }
        if (GetTickCount64() - start >= timeoutMs) {
            return false;
        }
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
                if ((exStyle & WS_EX_TOOLWINDOW) == 0) {
                    ++c->count;
                }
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
        std::printf("[FAIL] OleInitialize failed: 0x%08lX\n", static_cast<unsigned long>(ole.hr));
        return 1;
    }

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES};
    InitCommonControlsEx(&icc);

    const DWORD pid = GetCurrentProcessId();
    std::error_code ec;
    const std::filesystem::path tempRoot(etab::ResolveLongPath(std::filesystem::temp_directory_path(ec).wstring()));
    const std::filesystem::path lockTestDir = tempRoot / (L"etab_m1_locktest_" + std::to_wstring(pid));
    std::filesystem::remove_all(lockTestDir, ec);
    if (!std::filesystem::create_directories(lockTestDir, ec)) {
        std::printf("[FAIL] Could not create temp test dir\n");
        return 1;
    }

    // Verify AppConfig atomic save & load.
    const std::filesystem::path cfgTestPath = tempRoot / (L"etab_m1_cfg_" + std::to_wstring(pid) + L".json");
    {
        etab::AppConfig cfg;
        cfg.default_path = L"C:\\Windows";
        cfg.show_status_bar = true;
        cfg.max_live_tabs = 16;
        if (!etab::SaveAppConfigAtomic(cfgTestPath, cfg)) {
            std::printf("[FAIL] SaveAppConfigAtomic failed\n");
            return 1;
        }
        auto loaded = etab::LoadAppConfig(cfgTestPath);
        std::filesystem::remove(cfgTestPath, ec);
        if (loaded.default_path != cfg.default_path || loaded.max_live_tabs != 16) {
            std::printf("[FAIL] LoadAppConfig roundtrip mismatch\n");
            return 1;
        }
    }

    {
        etab::AppConfig cfg;
        etab::MainWindow win(cfg);
        if (!win.Create(SW_SHOWNA)) {
            std::printf("[FAIL] MainWindow::Create failed\n");
            return 1;
        }

        // 1. Open 10 tabs (Tab 0 = lockTestDir)
        win.OpenNewTabPath(lockTestDir.wstring(), true);

        const std::vector<std::wstring> paths = {
            L"C:\\",
            L"C:\\Windows",
            tempRoot.wstring(),
            L"C:\\Users",
            L"C:\\Program Files",
            L"C:\\",
            L"C:\\Windows\\System32",
            tempRoot.wstring(),
            L"C:\\",
        };
        for (const auto& p : paths) {
            win.OpenNewTabPath(p, true);
        }

        if (win.TabCount() != 10) {
            std::printf("[FAIL] Expected 10 tabs, got %zu\n", win.TabCount());
            return 1;
        }

        // Wait for all 10 tabs to initialize and complete navigation.
        bool allNavigated = PumpUntil(15000, [&]() {
            for (size_t i = 0; i < win.TabCount(); ++i) {
                auto* t = win.TabAt(i);
                if (!t || !t->HasCompletedNavigation()) {
                    return false;
                }
            }
            return true;
        });
        if (!allNavigated) {
            std::printf("[FAIL] Timed out waiting for 10 tabs to complete navigation\n");
            return 1;
        }

        // Verify IExplorerPaneVisibility was queried and Ribbon/Commands were blocked.
        uint32_t totalQueries = 0;
        uint32_t totalNavAllowed = 0;
        uint32_t totalRibbonBlocked = 0;
        for (size_t i = 0; i < win.TabCount(); ++i) {
            if (const auto* site = win.TabAt(i)->Site()) {
                totalQueries += site->PaneVisibilityQueryCount();
                totalNavAllowed += site->NavPaneAllowedCount();
                totalRibbonBlocked += site->RibbonBlockedCount();
            }
        }
        std::printf("[INFO] PaneVisibility queries=%u, NavPaneAllowed=%u, Ribbon/CommandsBlocked=%u\n",
                    totalQueries, totalNavAllowed, totalRibbonBlocked);
        if (totalQueries == 0 || totalNavAllowed == 0 || totalRibbonBlocked == 0) {
            std::printf("[FAIL] IExplorerPaneVisibility was not invoked as expected\n");
            return 1;
        }

        // Verify single top-level visible window (Single Taskbar).
        const int topWinCount = CountTopLevelVisibleWindowsForCurrentProcess();
        std::printf("[INFO] Top-level visible window count: %d\n", topWinCount);
        if (topWinCount != 1) {
            std::printf("[FAIL] Expected exactly 1 top-level visible window, got %d\n", topWinCount);
            return 1;
        }

        // Measure tab switch latency across all 10 tabs.
        const auto t0 = std::chrono::steady_clock::now();
        for (size_t i = 0; i < win.TabCount(); ++i) {
            win.SwitchToTab(i);
        }
        const auto t1 = std::chrono::steady_clock::now();
        const double totalMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
        const double avgMs = totalMs / static_cast<double>(win.TabCount());
        std::printf("[INFO] 10-tab switch total=%.3f ms, avg=%.3f ms/tab\n", totalMs, avgMs);

        // 2. Directory handle leak check: close tab 0 (lockTestDir) and immediately delete lockTestDir.
        win.SwitchToTab(0);
        PumpMessagesFor(100);
        win.CloseTab(0);
        PumpMessagesFor(150);

        if (!RemoveDirectoryW(lockTestDir.c_str())) {
            const DWORD err = GetLastError();
            std::printf("[FAIL] RemoveDirectoryW failed after closing tab (GetLastError=%lu)\n", err);
            return 1;
        }
        std::printf("[PASS] Temp directory deleted cleanly immediately after tab close (no handle leak)\n");

        // 3. 20-cycle open/close resource stability check.
        // Warmup 2 cycles before capturing baseline so one-time shell DLL caches settle.
        for (int w = 0; w < 2; ++w) {
            size_t idx = win.OpenNewTabPath(L"C:\\Windows", true);
            PumpUntil(5000, [&]() {
                auto* t = win.TabAt(idx);
                return t && t->HasCompletedNavigation();
            });
            win.CloseTab(idx);
            PumpMessagesFor(50);
        }

        const DWORD baseGdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        const DWORD baseUser = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
        DWORD baseHandles = 0;
        GetProcessHandleCount(GetCurrentProcess(), &baseHandles);

        for (int c = 0; c < 20; ++c) {
            size_t idx = win.OpenNewTabPath(L"C:\\", true);
            PumpUntil(5000, [&]() {
                auto* t = win.TabAt(idx);
                return t && t->HasCompletedNavigation();
            });
            win.CloseTab(idx);
            PumpMessagesFor(30);
        }
        PumpMessagesFor(200);

        const DWORD endGdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        const DWORD endUser = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
        DWORD endHandles = 0;
        GetProcessHandleCount(GetCurrentProcess(), &endHandles);

        std::printf("[INFO] 20-cycle resources: GDI %lu -> %lu, USER %lu -> %lu, Handles %lu -> %lu\n",
                    baseGdi, endGdi, baseUser, endUser, baseHandles, endHandles);

        const long gdiDelta = static_cast<long>(endGdi) - static_cast<long>(baseGdi);
        const long userDelta = static_cast<long>(endUser) - static_cast<long>(baseUser);
        if (gdiDelta > 60 || userDelta > 60) {
            std::printf("[FAIL] Excessive GDI/USER object growth after 20 cycles (gdiDelta=%ld, userDelta=%ld)\n",
                        gdiDelta, userDelta);
            return 1;
        }

        win.Destroy();
        PumpMessagesFor(100);
    }

    std::printf("[PASS] All M1 smoke checks passed.\n");
    return 0;
}
