#include "app/AppConfig.h"
#include "app/TextUtils.h"
#include "ipc/IpcServer.h"
#include "ui/MainWindow.h"

#include <windows.h>
#include <commctrl.h>
#include <nlohmann/json.hpp>
#include <ole2.h>

#include <atomic>
#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <thread>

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

std::string WideToUtf8(const std::wstring& wide) {
    if (wide.empty()) return {};
    int len = WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), len, nullptr, nullptr);
    return out;
}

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

bool PathsEqualInsensitive(const std::wstring& a, const std::wstring& b) {
    auto norm = [](std::wstring s) {
        for (auto& ch : s) ch = static_cast<wchar_t>(std::towlower(ch));
        while (s.size() > 3 && s.back() == L'\\') s.pop_back();
        return s;
    };
    return norm(a) == norm(b);
}

std::wstring ReadClipboardText() {
    std::wstring text;
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (OpenClipboard(nullptr)) {
            HANDLE hData = GetClipboardData(CF_UNICODETEXT);
            if (hData) {
                const wchar_t* ptr = static_cast<const wchar_t*>(GlobalLock(hData));
                if (ptr) {
                    text.assign(ptr);
                    GlobalUnlock(hData);
                }
            }
            CloseClipboard();
            break;
        }
        Sleep(10);
    }
    return text;
}

template <typename Fn>
void RunWithPumpedUi(Fn&& workerFn) {
    std::atomic<bool> done{false};
    std::thread worker([&]() {
        workerFn();
        done.store(true, std::memory_order_release);
    });
    MSG msg{};
    while (!done.load(std::memory_order_acquire)) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
    }
    worker.join();
}

}  // namespace

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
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
    const std::filesystem::path dataDir = tempRoot / (L"etab_m3_data_" + std::to_wstring(pid));
    const std::filesystem::path testDir = tempRoot / (L"etab_m3_files_" + std::to_wstring(pid));
    const std::filesystem::path subDir = testDir / L"sub";
    const std::filesystem::path alphaFile = testDir / L"alpha.txt";
    const std::filesystem::path betaFile = testDir / L"beta_target.txt";

    std::filesystem::remove_all(dataDir, ec);
    std::filesystem::remove_all(testDir, ec);
    if (!std::filesystem::create_directories(dataDir, ec) ||
        !std::filesystem::create_directories(subDir, ec)) {
        std::printf("[FAIL] Failed to create M3 test dirs\n");
        return 1;
    }
    {
        std::ofstream(alphaFile) << "alpha\n";
        std::ofstream(betaFile) << "beta\n";
    }

    {
        etab::AppConfig cfg;
        etab::MainWindow win(cfg, dataDir);
        if (!win.Create(SW_SHOWNA, false)) {
            std::printf("[FAIL] MainWindow::Create failed\n");
            return 1;
        }
        win.OpenNewTabPath(L"C:\\", true);
        PumpUntil(8000, [&]() {
            return win.TabAt(0) && win.TabAt(0)->HasCompletedNavigation();
        });

        const std::wstring pipeName = win.ProcessPipeName();
        const uint64_t tab0Id = win.TabAt(0)->Id();

        // 1. ping
        std::string pingRespStr;
        bool pingOk = false;
        RunWithPumpedUi([&]() {
            pingOk = etab::IpcServer::SendCommandToPipe(pipeName, R"({"cmd":"ping"})", &pingRespStr);
        });
        if (!pingOk) {
            std::printf("[FAIL] IPC ping failed\n");
            return 1;
        }
        auto pingJson = nlohmann::json::parse(pingRespStr);
        if (!pingJson.value("ok", false) || pingJson.value("pid", DWORD{0}) != pid) {
            std::printf("[FAIL] IPC ping payload mismatch: %s\n", pingRespStr.c_str());
            return 1;
        }
        std::printf("[PASS] IPC ping verified (%s)\n", pingRespStr.c_str());

        // 2. open_folder in new_tab
        std::string openRespStr;
        bool openOk = false;
        const std::string openReq = nlohmann::json({
            {"cmd", "open_folder"},
            {"path", WideToUtf8(subDir.wstring())},
            {"new_tab", true},
            {"activate", true},
        }).dump();
        RunWithPumpedUi([&]() {
            openOk = etab::IpcServer::SendCommandToPipe(pipeName, openReq, &openRespStr);
        });
        if (!openOk || !nlohmann::json::parse(openRespStr).value("ok", false)) {
            std::printf("[FAIL] IPC open_folder failed: %s\n", openRespStr.c_str());
            return 1;
        }
        bool subReady = PumpUntil(8000, [&]() {
            return win.TabCount() == 2 && win.ActiveTab() &&
                   win.ActiveTab()->HasCompletedNavigation() &&
                   PathsEqualInsensitive(win.ActiveTab()->CurrentFileSystemPath(), subDir.wstring());
        });
        if (!subReady) {
            std::printf("[FAIL] IPC open_folder did not complete navigation to subDir\n");
            return 1;
        }
        std::printf("[PASS] IPC open_folder(new_tab=true) verified\n");

        // 3. get_active_tab & get_all_tabs
        std::string activeRespStr;
        std::string allRespStr;
        bool activeOk = false;
        bool allOk = false;
        RunWithPumpedUi([&]() {
            activeOk = etab::IpcServer::SendCommandToPipe(pipeName, R"({"cmd":"get_active_tab"})", &activeRespStr);
            allOk = etab::IpcServer::SendCommandToPipe(pipeName, R"({"cmd":"get_all_tabs"})", &allRespStr);
        });
        if (!activeOk || !allOk) {
            std::printf("[FAIL] IPC get_active_tab/get_all_tabs send failed (activeOk=%d, allOk=%d)\n",
                        activeOk ? 1 : 0, allOk ? 1 : 0);
            return 1;
        }
        auto activeJson = nlohmann::json::parse(activeRespStr);
        auto allJson = nlohmann::json::parse(allRespStr);
        if (!activeJson.value("ok", false) || activeJson.value("id", uint64_t{0}) == 0 ||
            !allJson.value("ok", false) || allJson["tabs"].size() != 2 ||
            allJson.value("active_index", -1) != 1) {
            std::printf("[FAIL] get_active_tab / get_all_tabs mismatch: %s | %s\n",
                        activeRespStr.c_str(), allRespStr.c_str());
            return 1;
        }
        std::printf("[PASS] IPC get_active_tab & get_all_tabs verified\n");

        // 4. open_and_select target file in active tab
        const uint32_t prevNavCount = win.ActiveTab()->NavigationCompleteCount();
        std::string selRespStr;
        bool selOk = false;
        const std::string selReq = nlohmann::json({
            {"cmd", "open_and_select"},
            {"path", WideToUtf8(betaFile.wstring())},
            {"new_tab", false},
            {"activate", true},
        }).dump();
        RunWithPumpedUi([&]() {
            selOk = etab::IpcServer::SendCommandToPipe(pipeName, selReq, &selRespStr);
        });
        if (!selOk || !nlohmann::json::parse(selRespStr).value("ok", false)) {
            std::printf("[FAIL] IPC open_and_select failed: %s\n", selRespStr.c_str());
            return 1;
        }
        bool selNavDone = PumpUntil(10000, [&]() {
            return win.ActiveTab() &&
                   win.ActiveTab()->NavigationCompleteCount() > prevNavCount &&
                   PathsEqualInsensitive(win.ActiveTab()->CurrentFileSystemPath(), testDir.wstring());
        });
        if (!selNavDone) {
            std::printf("[FAIL] open_and_select did not navigate to parent dir\n");
            return 1;
        }
        // Allow DefView a brief tick if selection applies asynchronously after OnNavigationComplete.
        bool itemSelected = PumpUntil(3000, [&]() {
            return win.ActiveTab() && win.ActiveTab()->SelectedItemName() == L"beta_target.txt";
        });
        const std::wstring selectedName = win.ActiveTab()->SelectedItemName();
        std::printf("[INFO] SelectedItemName='%ls'\n", selectedName.c_str());
        if (!itemSelected) {
            std::printf("[FAIL] open_and_select did not select beta_target.txt\n");
            return 1;
        }
        std::printf("[PASS] IPC open_and_select verified\n");

        // 4b. open_and_select with new_tab=true targeting alphaFile
        const size_t tabsBeforeNewSel = win.TabCount();
        std::string newSelRespStr;
        bool newSelOk = false;
        const std::string newSelReq = nlohmann::json({
            {"cmd", "open_and_select"},
            {"path", WideToUtf8(alphaFile.wstring())},
            {"new_tab", true},
            {"activate", true},
        }).dump();
        RunWithPumpedUi([&]() {
            newSelOk = etab::IpcServer::SendCommandToPipe(pipeName, newSelReq, &newSelRespStr);
        });
        if (!newSelOk || !nlohmann::json::parse(newSelRespStr).value("ok", false)) {
            std::printf("[FAIL] IPC open_and_select(new_tab=true) failed: %s\n", newSelRespStr.c_str());
            return 1;
        }
        bool newTabSelDone = PumpUntil(10000, [&]() {
            return win.TabCount() == tabsBeforeNewSel + 1 &&
                   win.ActiveTab() &&
                   win.ActiveTab()->HasCompletedNavigation() &&
                   PathsEqualInsensitive(win.ActiveTab()->CurrentFileSystemPath(), testDir.wstring()) &&
                   win.ActiveTab()->SelectedItemName() == L"alpha.txt";
        });
        if (!newTabSelDone) {
            std::printf("[FAIL] IPC open_and_select(new_tab=true) did not select alpha.txt (got '%ls')\n",
                        win.ActiveTab() ? win.ActiveTab()->SelectedItemName().c_str() : L"");
            return 1;
        }
        std::printf("[PASS] IPC open_and_select(new_tab=true) selected alpha.txt\n");

        // 4c. open_and_select with new_tab=false on the same already-open tab targeting betaFile
        std::string sameDirSelRespStr;
        bool sameDirSelOk = false;
        const std::string sameDirSelReq = nlohmann::json({
            {"cmd", "open_and_select"},
            {"path", WideToUtf8(betaFile.wstring())},
            {"new_tab", false},
            {"activate", true},
        }).dump();
        RunWithPumpedUi([&]() {
            sameDirSelOk = etab::IpcServer::SendCommandToPipe(pipeName, sameDirSelReq, &sameDirSelRespStr);
        });
        if (!sameDirSelOk || !nlohmann::json::parse(sameDirSelRespStr).value("ok", false)) {
            std::printf("[FAIL] IPC open_and_select(same dir) failed: %s\n", sameDirSelRespStr.c_str());
            return 1;
        }
        bool sameDirSelected = PumpUntil(5000, [&]() {
            return win.ActiveTab() && win.ActiveTab()->SelectedItemName() == L"beta_target.txt";
        });
        if (!sameDirSelected) {
            std::printf("[FAIL] IPC open_and_select(same dir) did not select beta_target.txt\n");
            return 1;
        }

        // 4d. Ctrl+Shift+C (CopySelectedPathsOrCurrentFolder) with selected file
        if (!win.CopySelectedPathsOrCurrentFolder()) {
            std::printf("[FAIL] CopySelectedPathsOrCurrentFolder (selected file) returned false\n");
            return 1;
        }
        const std::wstring clipSelected = ReadClipboardText();
        if (!PathsEqualInsensitive(clipSelected, betaFile.wstring())) {
            std::printf("[FAIL] Clipboard mismatch for selected file: got '%ls', expected '%ls'\n",
                        clipSelected.c_str(), betaFile.c_str());
            return 1;
        }
        std::printf("[PASS] CopySelectedPathsOrCurrentFolder copied selected file path\n");

        // 4e. Navigate active tab to empty subDir (no selection) and copy current folder path
        const uint32_t navBeforeEmpty = win.ActiveTab()->NavigationCompleteCount();
        win.ActiveTab()->NavigateToPath(subDir.wstring());
        bool emptyReady = PumpUntil(8000, [&]() {
            return win.ActiveTab() &&
                   win.ActiveTab()->NavigationCompleteCount() > navBeforeEmpty &&
                   PathsEqualInsensitive(win.ActiveTab()->CurrentFileSystemPath(), subDir.wstring());
        });
        if (!emptyReady) {
            std::printf("[FAIL] Failed to navigate to empty subDir for copy fallback test\n");
            return 1;
        }
        PumpMessagesFor(100);
        if (!win.CopySelectedPathsOrCurrentFolder()) {
            std::printf("[FAIL] CopySelectedPathsOrCurrentFolder (folder fallback) returned false\n");
            return 1;
        }
        const std::wstring clipFallback = ReadClipboardText();
        if (!PathsEqualInsensitive(clipFallback, subDir.wstring())) {
            std::printf("[FAIL] Clipboard mismatch for folder fallback: got '%ls', expected '%ls'\n",
                        clipFallback.c_str(), subDir.c_str());
            return 1;
        }
        std::printf("[PASS] CopySelectedPathsOrCurrentFolder fallback to current folder path verified\n");

        // 5. open_folder targeting specific tab_id
        std::string tab0RespStr;
        bool tab0Ok = false;
        const std::string tab0Req = nlohmann::json({
            {"cmd", "open_folder"},
            {"path", "C:\\Windows"},
            {"tab_id", tab0Id},
            {"activate", false},
        }).dump();
        RunWithPumpedUi([&]() {
            tab0Ok = etab::IpcServer::SendCommandToPipe(pipeName, tab0Req, &tab0RespStr);
        });
        if (!tab0Ok || !nlohmann::json::parse(tab0RespStr).value("ok", false)) {
            std::printf("[FAIL] IPC open_folder by tab_id failed: %s\n", tab0RespStr.c_str());
            return 1;
        }
        bool tab0Nav = PumpUntil(8000, [&]() {
            return PathsEqualInsensitive(win.TabAt(0)->CurrentFileSystemPath(), L"C:\\Windows");
        });
        if (!tab0Nav) {
            std::printf("[FAIL] Tab 0 did not navigate to C:\\Windows\n");
            return 1;
        }

        // 6. activate_window
        std::string actRespStr;
        bool actOk = false;
        RunWithPumpedUi([&]() {
            actOk = etab::IpcServer::SendCommandToPipe(pipeName, R"({"cmd":"activate_window"})", &actRespStr);
        });
        if (!actOk || !nlohmann::json::parse(actRespStr).value("ok", false)) {
            std::printf("[FAIL] IPC activate_window failed\n");
            return 1;
        }
        std::printf("[PASS] IPC tab_id routing & activate_window verified\n");

        win.Destroy();
        PumpMessagesFor(150);
    }

    std::filesystem::remove_all(dataDir, ec);
    DeleteFileW(alphaFile.c_str());
    DeleteFileW(betaFile.c_str());
    if (!RemoveDirectoryW(subDir.c_str()) || !RemoveDirectoryW(testDir.c_str())) {
        std::printf("[FAIL] Failed to remove M3 test dir cleanly (err=%lu)\n", GetLastError());
        return 1;
    }

    std::printf("[PASS] All M3 IPC smoke checks passed.\n");
    return 0;
}
