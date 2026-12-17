#pragma once

#include "app/AppConfig.h"

#include <windows.h>

#include <optional>

namespace etab {

struct SettingsDialogResult {
    AppConfig config;
    bool folderTakeoverEnabled = false;
    bool startWithWindowsEnabled = false;
};

std::optional<SettingsDialogResult> ShowSettingsDialog(
    HWND owner,
    const AppConfig& currentConfig,
    bool currentFolderTakeover,
    bool currentStartWithWindows = false);

}  // namespace etab
