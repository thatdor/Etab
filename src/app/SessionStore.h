#pragma once

#include <windows.h>

#include <filesystem>
#include <string>
#include <vector>

namespace etab {

struct SavedTab {
    std::wstring path;
    bool pinned = false;
};

struct WindowPlacementState {
    int x = CW_USEDEFAULT;
    int y = CW_USEDEFAULT;
    int width = 1200;
    int height = 800;
    bool maximized = false;
    bool valid = false;
};

struct SessionState {
    int active_index = 0;
    WindowPlacementState window;
    std::vector<SavedTab> tabs;
};

SessionState LoadSession(const std::filesystem::path& path);
bool SaveSessionAtomic(const std::filesystem::path& path, const SessionState& state);

}  // namespace etab
