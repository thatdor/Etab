#pragma once

#include <filesystem>
#include <string>

namespace etab {

enum class BookmarkClipMode {
    Left,
    Right,
};

struct AppConfig {
    std::wstring default_path;
    bool show_status_bar = true;
    int max_live_tabs = 16;
    int closed_tab_history_limit = 32;
    int window_width = 1200;
    int window_height = 800;

    // M2 extensions
    bool show_bookmark_bar = true;
    int bookmark_max_width_dip = 140;
    BookmarkClipMode bookmark_clip_mode = BookmarkClipMode::Left;
    bool double_click_blank_go_up = true;
    bool double_click_tabbar_new_tab = true;
    bool restore_last_session = true;
    bool close_menu_on_middle_click = false;

    // M4 optional integration (default OFF)
    bool intercept_win_e = false;
};

AppConfig LoadAppConfig(const std::filesystem::path& path);
bool SaveAppConfigAtomic(const std::filesystem::path& path, const AppConfig& cfg);

}  // namespace etab
