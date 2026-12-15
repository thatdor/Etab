#pragma once

#include "app/AppConfig.h"

#include <windows.h>

#include <optional>

namespace etab {

struct SettingsDialogResult {
    AppConfig config;
    bool folderTakeoverEnabled = false;
};

std::optional<SettingsDialogResult> ShowSettingsDialog(
    HWND owner,
    const AppConfig& currentConfig,
    bool currentFolderTakeover);

}  // namespace etab
