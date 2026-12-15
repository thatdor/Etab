#include "app/AppConfig.h"
#include "input/AcceleratorRouter.h"
#include "shell/PidlUtils.h"
#include "ui/MainWindow.h"

#include <windows.h>
#include <commctrl.h>
#include <ole2.h>
#include <shellapi.h>

#include <filesystem>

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

std::filesystem::path GetExeDir() {
    wchar_t buf[MAX_PATH]{};
    DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return std::filesystem::current_path();
    }
    return std::filesystem::path(buf).parent_path();
}

}  // namespace

int WINAPI wWinMain(HINSTANCE /*hInstance*/, HINSTANCE /*hPrevInstance*/, PWSTR /*pCmdLine*/, int nCmdShow) {
    OleScope ole;
    if (FAILED(ole.hr)) {
        return 1;
    }

    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES | ICC_BAR_CLASSES;
    InitCommonControlsEx(&icc);

    const std::filesystem::path dataDir = GetExeDir();
    const std::filesystem::path configPath = dataDir / L"config.json";
    etab::AppConfig config = etab::LoadAppConfig(configPath);

    int exitCode = 0;
    {
        etab::MainWindow mainWindow(config, dataDir);
        if (!mainWindow.Create(nCmdShow)) {
            return 1;
        }

        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        etab::UniquePidl cliPidl;
        if (argv) {
            if (argc > 1 && argv[1] && argv[1][0] != L'\0') {
                cliPidl = etab::ParsePathToPidl(argv[1]);
            }
            LocalFree(argv);
        }

        bool restored = false;
        if (config.restore_last_session) {
            restored = mainWindow.RestoreSession();
        }

        if (cliPidl) {
            mainWindow.OpenNewTab(cliPidl.get(), true);
        } else if (!restored) {
            mainWindow.OpenNewTab(nullptr, true);
        }

        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (etab::AcceleratorRouter::ProcessMessage(mainWindow, msg)) {
                continue;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        exitCode = static_cast<int>(msg.wParam);
    }

    return exitCode;
}
