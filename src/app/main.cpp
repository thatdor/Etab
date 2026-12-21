#include "app/AppConfig.h"
#include "app/SingleInstance.h"
#include "app/TextUtils.h"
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
    const std::filesystem::path mod = etab::GetCurrentModulePath();
    if (!mod.empty()) {
        return mod.parent_path();
    }
    return std::filesystem::current_path();
}

}  // namespace

int WINAPI wWinMain(HINSTANCE /*hInstance*/, HINSTANCE /*hPrevInstance*/, PWSTR pCmdLine, int nCmdShow) {
    const etab::LaunchArguments args = etab::ParseLaunchArguments(pCmdLine);

    etab::SingleInstanceGuard singleInstance;
    if (!args.newInstance) {
        singleInstance.Acquire();
        if (!singleInstance.IsPrimary()) {
            bool forwardedAll = false;
            if (!args.paths.empty()) {
                forwardedAll = true;
                for (size_t i = 0; i < args.paths.size(); ++i) {
                    const std::wstring& target = args.paths[i];
                    bool selectThis = args.selectMode;
                    if (!selectThis) {
                        const DWORD attrs = GetFileAttributesW(target.c_str());
                        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                            selectThis = true;
                        }
                    }
                    nlohmann::json req = {
                        {"cmd", selectThis ? "open_and_select" : "open_folder"},
                        {"path", etab::WideToUtf8(target)},
                        {"new_tab", true},
                        {"activate", i + 1 == args.paths.size()},
                    };
                    std::string resp;
                    if (!etab::IpcServer::SendSingleInstanceCommand(req.dump(), &resp, 2000)) {
                        forwardedAll = false;
                        break;
                    }
                }
            } else {
                nlohmann::json req = {{"cmd", "activate_window"}};
                std::string resp;
                forwardedAll = etab::IpcServer::SendSingleInstanceCommand(req.dump(), &resp, 2000);
            }
            if (forwardedAll) {
                return 0;
            }
            // Retry acquiring mutex once in case the previous primary exited during handoff.
            singleInstance.Acquire();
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

        if (!args.paths.empty()) {
            for (size_t i = 0; i < args.paths.size(); ++i) {
                const std::wstring& target = args.paths[i];
                const bool activate = (i + 1 == args.paths.size());
                bool selectThis = args.selectMode;
                if (!selectThis) {
                    const DWORD attrs = GetFileAttributesW(target.c_str());
                    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                        selectThis = true;
                    }
                }
                if (selectThis) {
                    mainWindow.OpenNewTabAndSelectFile(target, activate);
                } else {
                    mainWindow.OpenNewTabPath(target, activate);
                }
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
