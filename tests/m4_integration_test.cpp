#include "app/AppConfig.h"
#include "app/TextUtils.h"
#include "integration/ExplorerIntegration.h"
#include "integration/WinEHook.h"
#include "ui/MainWindow.h"

#include <windows.h>
#include <commctrl.h>
#include <ole2.h>
#include <psapi.h>

#include <cstdio>
#include <filesystem>
#include <functional>
#include <string>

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

bool RegistryKeyExists(HKEY root, const wchar_t* subkey) {
    HKEY h = nullptr;
    if (RegOpenKeyExW(root, subkey, 0, KEY_QUERY_VALUE, &h) == ERROR_SUCCESS) {
        RegCloseKey(h);
        return true;
    }
    return false;
}

std::wstring ReadRegistryStringValue(HKEY root, const wchar_t* subkey, const wchar_t* valueName) {
    HKEY h = nullptr;
    if (RegOpenKeyExW(root, subkey, 0, KEY_QUERY_VALUE, &h) != ERROR_SUCCESS) {
        return {};
    }
    wchar_t buf[1024]{};
    DWORD bytes = sizeof(buf);
    DWORD type = 0;
    LONG rc = RegQueryValueExW(h, valueName, nullptr, &type, reinterpret_cast<BYTE*>(buf), &bytes);
    RegCloseKey(h);
    if (rc != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) {
        return {};
    }
    return std::wstring(buf);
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
    const std::filesystem::path dataDir = tempRoot / (L"etab_m4_data_" + std::to_wstring(pid));
    std::filesystem::remove_all(dataDir, ec);
    std::filesystem::create_directories(dataDir, ec);

    // 1. HKCU Default Folder Takeover roundtrip & clean rollback
    const bool hadBefore = etab::IsDefaultFolderTakeoverEnabled();
    if (hadBefore) {
        std::printf("[FAIL] Expected HKCU takeover to start disabled\n");
        return 1;
    }
    const std::wstring fakeExe = L"D:\\mycode\\Etab\\build\\release\\Etab.exe";
    if (!etab::EnableDefaultFolderTakeover(fakeExe) || !etab::IsDefaultFolderTakeoverEnabled()) {
        std::printf("[FAIL] EnableDefaultFolderTakeover failed\n");
        return 1;
    }
    const std::wstring folderCmd = ReadRegistryStringValue(
        HKEY_CURRENT_USER, L"Software\\Classes\\Folder\\shell\\open\\command", nullptr);
    const std::wstring driveCmd = ReadRegistryStringValue(
        HKEY_CURRENT_USER, L"Software\\Classes\\Drive\\shell\\open\\command", nullptr);
    if (folderCmd.find(L"Etab.exe") == std::wstring::npos ||
        driveCmd.find(L"Etab.exe") == std::wstring::npos) {
        std::printf("[FAIL] HKCU takeover command values unexpected\n");
        etab::DisableDefaultFolderTakeover();
        return 1;
    }
    if (!etab::DisableDefaultFolderTakeover() ||
        etab::IsDefaultFolderTakeoverEnabled() ||
        RegistryKeyExists(HKEY_CURRENT_USER, L"Software\\Classes\\Folder\\shell\\open") ||
        RegistryKeyExists(HKEY_CURRENT_USER, L"Software\\Classes\\Drive\\shell\\open")) {
        std::printf("[FAIL] DisableDefaultFolderTakeover did not cleanly remove HKCU keys\n");
        return 1;
    }
    std::printf("[PASS] HKCU default folder takeover enable/rollback verified\n");

    // 2. WinEHook install/uninstall lifecycle (5 cycles)
    {
        HWND dummyHwnd = CreateWindowExW(
            0, L"STATIC", L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!dummyHwnd) {
            std::printf("[FAIL] Failed to create dummy HWND for WinEHook\n");
            return 1;
        }
        etab::WinEHook hook;
        for (int i = 0; i < 5; ++i) {
            if (!hook.Install(dummyHwnd, WM_APP + 13) || !hook.IsInstalled()) {
                std::printf("[FAIL] WinEHook::Install failed at cycle %d\n", i);
                DestroyWindow(dummyHwnd);
                return 1;
            }
            hook.Uninstall();
            if (hook.IsInstalled()) {
                std::printf("[FAIL] WinEHook::Uninstall did not clear installed state\n");
                DestroyWindow(dummyHwnd);
                return 1;
            }
        }
        DestroyWindow(dummyHwnd);
        std::printf("[PASS] WinEHook 5-cycle install/uninstall verified\n");
    }

    // 3. AppConfig M4 fields roundtrip
    {
        const std::filesystem::path cfgPath = dataDir / L"config.json";
        etab::AppConfig cfg;
        cfg.intercept_win_e = true;
        cfg.show_bookmark_bar = false;
        cfg.double_click_blank_go_up = false;
        cfg.bookmark_max_width_dip = 96;
        cfg.bookmark_clip_mode = etab::BookmarkClipMode::Right;
        if (!etab::SaveAppConfigAtomic(cfgPath, cfg)) {
            std::printf("[FAIL] SaveAppConfigAtomic failed\n");
            return 1;
        }
        etab::AppConfig loaded = etab::LoadAppConfig(cfgPath);
        if (!loaded.intercept_win_e || loaded.show_bookmark_bar || loaded.double_click_blank_go_up ||
            loaded.bookmark_max_width_dip != 96 ||
            loaded.bookmark_clip_mode != etab::BookmarkClipMode::Right) {
            std::printf("[FAIL] M4 AppConfig roundtrip mismatch\n");
            return 1;
        }
        std::printf("[PASS] M4 AppConfig roundtrip verified\n");
    }

    // 4. 50-Tab Stress + 20-Tab Hibernation + Resource Stability
    {
        etab::AppConfig cfg;
        cfg.max_live_tabs = 16;
        etab::MainWindow win(cfg, dataDir);
        if (!win.Create(SW_SHOWNA, false)) {
            std::printf("[FAIL] MainWindow::Create failed\n");
            return 1;
        }

        // Open 20 tabs simultaneously; live initialized tabs must stay <= 16.
        for (int i = 0; i < 20; ++i) {
            const wchar_t* p = (i % 2 == 0) ? L"C:\\" : L"C:\\Windows";
            size_t idx = win.OpenNewTabPath(p, true);
            PumpUntil(5000, [&]() {
                return win.TabAt(idx) && win.TabAt(idx)->HasCompletedNavigation();
            });
        }
        size_t liveCount = 0;
        for (size_t i = 0; i < win.TabCount(); ++i) {
            if (win.TabAt(i)->IsInitialized()) ++liveCount;
        }
        std::printf("[INFO] 20 open tabs with max_live_tabs=16 -> live=%zu\n", liveCount);
        if (win.TabCount() != 20 || liveCount > 16) {
            std::printf("[FAIL] Live tabs exceeded max_live_tabs=16 (live=%zu)\n", liveCount);
            return 1;
        }

        // Close down to 1 tab before capturing 30-cycle stress baseline.
        while (win.TabCount() > 1) {
            win.CloseTab(win.TabCount() - 1);
        }
        PumpMessagesFor(150);

        const DWORD baseGdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        const DWORD baseUser = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
        DWORD baseHandles = 0;
        GetProcessHandleCount(GetCurrentProcess(), &baseHandles);

        for (int i = 0; i < 30; ++i) {
            size_t idx = win.OpenNewTabPath((i % 2 == 0) ? L"C:\\" : L"C:\\Windows", true);
            PumpUntil(5000, [&]() {
                return win.TabAt(idx) && win.TabAt(idx)->HasCompletedNavigation();
            });
            win.CloseTab(idx);
            PumpMessagesFor(20);
        }
        PumpMessagesFor(200);

        const DWORD endGdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        const DWORD endUser = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
        DWORD endHandles = 0;
        GetProcessHandleCount(GetCurrentProcess(), &endHandles);

        PROCESS_MEMORY_COUNTERS_EX pmc{};
        pmc.cb = sizeof(pmc);
        GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc));
        const double wsMb = static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);

        std::printf("[INFO] 50-tab total stress (last 30 cycles): GDI %lu->%lu, USER %lu->%lu, Handles %lu->%lu, WS=%.1f MB\n",
                    baseGdi, endGdi, baseUser, endUser, baseHandles, endHandles, wsMb);

        const long gdiDelta = static_cast<long>(endGdi) - static_cast<long>(baseGdi);
        const long userDelta = static_cast<long>(endUser) - static_cast<long>(baseUser);
        if (gdiDelta > 80 || userDelta > 80) {
            std::printf("[FAIL] Excessive GDI/USER growth after 50-tab stress (gdiDelta=%ld, userDelta=%ld)\n",
                        gdiDelta, userDelta);
            return 1;
        }

        win.Destroy();
        PumpMessagesFor(150);
    }

    std::filesystem::remove_all(dataDir, ec);
    std::printf("[PASS] All M4 integration & stress checks passed.\n");
    return 0;
}
