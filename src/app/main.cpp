#include "app/AppConfig.h"
#include "app/SingleInstance.h"
#include "input/AcceleratorRouter.h"
#include "ipc/IpcServer.h"
#include "shell/PidlUtils.h"
#include "ui/MainWindow.h"

#include <windows.h>
#include <commctrl.h>
#include <nlohmann/json.hpp>
#include <ole2.h>
#include <shellapi.h>

#include <filesystem>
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

std::filesystem::path GetExeDir() {
    wchar_t buf[MAX_PATH]{};
    DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return std::filesystem::current_path();
    }
    return std::filesystem::path(buf).parent_path();
}

std::string WideToUtf8(const std::wstring& wide) {
    if (wide.empty()) {
        return {};
    }
    int len = WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) {
        return {};
    }
    std::string utf8(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), utf8.data(), len, nullptr, nullptr);
    return utf8;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE /*hInstance*/, HINSTANCE /*hPrevInstance*/, PWSTR pCmdLine, int nCmdShow) {
    const etab::LaunchArguments args = etab::ParseLaunchArguments(pCmdLine);

    etab::SingleInstanceGuard singleInstance;
    if (!args.newInstance) {
        singleInstance.Acquire();
        if (!singleInstance.IsPrimary()) {
            nlohmann::json req;
            if (!args.path.empty()) {
                req = {
                    {"cmd", args.selectMode ? "open_and_select" : "open_folder"},
                    {"path", WideToUtf8(args.path)},
                    {"new_tab", true},
                    {"activate", true},
                };
            } else {
                req = {{"cmd", "activate_window"}};
            }
            std::string resp;
            if (etab::IpcServer::SendSingleInstanceCommand(req.dump(), &resp, 2000)) {
                return 0;
            }
        }
    }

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
        if (!mainWindow.Create(nCmdShow, !args.newInstance)) {
            return 1;
        }

        bool restored = false;
        if (config.restore_last_session) {
            restored = mainWindow.RestoreSession();
        }

        if (!args.path.empty()) {
            if (args.selectMode) {
                std::filesystem::path p(args.path);
                etab::UniquePidl parentPidl = etab::ParsePathToPidl(p.parent_path().wstring());
                const size_t idx = mainWindow.OpenNewTab(parentPidl.get(), true);
                if (auto* t = mainWindow.TabAt(idx)) {
                    t->NavigateAndSelectFile(args.path);
                }
            } else {
                mainWindow.OpenNewTabPath(args.path, true);
            }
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
