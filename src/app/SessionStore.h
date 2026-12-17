#pragma once

#include <windows.h>

#include <filesystem>
#include <string>
#include <vector>

namespace etab {

struct SavedTab {
    std::wstring path;
    bool pinned = false;
    std::wstring custom_title;
    bool has_color = false;
    COLORREF color = 0;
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

    // Dual-pane state
    bool split_view = false;
    double split_ratio = 0.5;
    int active_pane = 0;
    int right_active_index = 0;
    std::vector<SavedTab> right_tabs;
};

struct WorkspaceProfile {
    std::wstring name;
    SessionState session;
};

SessionState LoadSession(const std::filesystem::path& path);
bool SaveSessionAtomic(const std::filesystem::path& path, const SessionState& state);

std::vector<WorkspaceProfile> LoadWorkspaces(const std::filesystem::path& path);
bool SaveWorkspacesAtomic(const std::filesystem::path& path, const std::vector<WorkspaceProfile>& profiles);

}  // namespace etab
