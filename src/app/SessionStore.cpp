#include "app/SessionStore.h"

#include <nlohmann/json.hpp>
#include <wil/resource.h>

#include <algorithm>
#include <fstream>
#include <sstream>

namespace etab {
namespace {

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

std::wstring Utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) {
        return {};
    }
    int len = MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (len <= 0) {
        return {};
    }
    std::wstring wide(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), len);
    return wide;
}

void ParseTabsArray(const nlohmann::json& arr, std::vector<SavedTab>& out) {
    if (!arr.is_array()) {
        return;
    }
    for (const auto& item : arr) {
        if (!item.is_object()) {
            continue;
        }
        SavedTab tab;
        if (item.contains("path") && item["path"].is_string()) {
            tab.path = Utf8ToWide(item["path"].get<std::string>());
        }
        if (item.contains("pinned") && item["pinned"].is_boolean()) {
            tab.pinned = item["pinned"].get<bool>();
        }
        if (item.contains("custom_title") && item["custom_title"].is_string()) {
            tab.custom_title = Utf8ToWide(item["custom_title"].get<std::string>());
        }
        if (item.contains("has_color") && item["has_color"].is_boolean()) {
            tab.has_color = item["has_color"].get<bool>();
        }
        if (item.contains("color") && item["color"].is_number_unsigned()) {
            tab.color = static_cast<COLORREF>(item["color"].get<uint32_t>());
        } else if (item.contains("color") && item["color"].is_number_integer()) {
            tab.color = static_cast<COLORREF>(item["color"].get<int64_t>());
        }
        out.push_back(std::move(tab));
    }
}

nlohmann::json SerializeTabsArray(const std::vector<SavedTab>& tabs) {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& tab : tabs) {
        nlohmann::json entry = {
            {"path", WideToUtf8(tab.path)},
            {"pinned", tab.pinned},
        };
        if (!tab.custom_title.empty()) {
            entry["custom_title"] = WideToUtf8(tab.custom_title);
        }
        if (tab.has_color) {
            entry["has_color"] = true;
            entry["color"] = static_cast<uint32_t>(tab.color);
        }
        arr.push_back(std::move(entry));
    }
    return arr;
}

SessionState ParseSessionJson(const nlohmann::json& j) {
    SessionState state;
    if (!j.is_object()) {
        return state;
    }
    if (auto it = j.find("active_index"); it != j.end() && it->is_number_integer()) {
        state.active_index = std::max(0, it->get<int>());
    }
    if (auto wit = j.find("window"); wit != j.end() && wit->is_object()) {
        const auto& w = *wit;
        if (w.contains("x") && w["x"].is_number_integer() &&
            w.contains("y") && w["y"].is_number_integer() &&
            w.contains("width") && w["width"].is_number_integer() &&
            w.contains("height") && w["height"].is_number_integer()) {
            state.window.x = w["x"].get<int>();
            state.window.y = w["y"].get<int>();
            state.window.width = std::clamp(w["width"].get<int>(), 480, 7680);
            state.window.height = std::clamp(w["height"].get<int>(), 360, 4320);
            state.window.valid = true;
        }
        if (w.contains("maximized") && w["maximized"].is_boolean()) {
            state.window.maximized = w["maximized"].get<bool>();
        }
    }
    if (auto tit = j.find("tabs"); tit != j.end()) {
        ParseTabsArray(*tit, state.tabs);
    }
    if (auto it = j.find("split_view"); it != j.end() && it->is_boolean()) {
        state.split_view = it->get<bool>();
    }
    if (auto it = j.find("split_ratio"); it != j.end() && it->is_number()) {
        state.split_ratio = std::clamp(it->get<double>(), 0.2, 0.8);
    }
    if (auto it = j.find("active_pane"); it != j.end() && it->is_number_integer()) {
        state.active_pane = std::clamp(it->get<int>(), 0, 1);
    }
    if (auto it = j.find("right_active_index"); it != j.end() && it->is_number_integer()) {
        state.right_active_index = std::max(0, it->get<int>());
    }
    if (auto rtit = j.find("right_tabs"); rtit != j.end()) {
        ParseTabsArray(*rtit, state.right_tabs);
    }
    return state;
}

nlohmann::json SerializeSessionJson(const SessionState& state, bool includeWindow) {
    nlohmann::json j = {
        {"version", 1},
        {"active_index", state.active_index},
        {"tabs", SerializeTabsArray(state.tabs)},
    };
    if (includeWindow && state.window.valid) {
        j["window"] = {
            {"x", state.window.x},
            {"y", state.window.y},
            {"width", state.window.width},
            {"height", state.window.height},
            {"maximized", state.window.maximized},
        };
    }
    if (state.split_view || !state.right_tabs.empty()) {
        j["split_view"] = state.split_view;
        j["split_ratio"] = state.split_ratio;
        j["active_pane"] = state.active_pane;
        j["right_active_index"] = state.right_active_index;
        j["right_tabs"] = SerializeTabsArray(state.right_tabs);
    }
    return j;
}

bool WriteStringAtomic(const std::filesystem::path& path, const std::string& data) {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }

    std::filesystem::path tmpPath = path;
    tmpPath += L".tmp";

    wil::unique_hfile hFile(CreateFileW(
        tmpPath.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr));
    if (!hFile.is_valid()) {
        return false;
    }

    DWORD written = 0;
    const DWORD total = static_cast<DWORD>(data.size());
    if (total > 0 && (!WriteFile(hFile.get(), data.data(), total, &written, nullptr) || written != total)) {
        hFile.reset();
        DeleteFileW(tmpPath.c_str());
        return false;
    }

    if (!FlushFileBuffers(hFile.get())) {
        hFile.reset();
        DeleteFileW(tmpPath.c_str());
        return false;
    }

    hFile.reset();
    if (!MoveFileExW(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }

    return true;
}

}  // namespace

SessionState LoadSession(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return {};
    }

    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        return {};
    }

    std::ostringstream ss;
    ss << ifs.rdbuf();
    const std::string content = ss.str();
    if (content.empty()) {
        return {};
    }

    try {
        const auto j = nlohmann::json::parse(content);
        return ParseSessionJson(j);
    } catch (...) {
        return SessionState{};
    }
}

bool SaveSessionAtomic(const std::filesystem::path& path, const SessionState& state) {
    const std::string data = SerializeSessionJson(state, true).dump(2) + "\n";
    return WriteStringAtomic(path, data);
}

std::vector<WorkspaceProfile> LoadWorkspaces(const std::filesystem::path& path) {
    std::vector<WorkspaceProfile> result;
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return result;
    }
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        return result;
    }
    std::ostringstream ss;
    ss << ifs.rdbuf();
    const std::string content = ss.str();
    if (content.empty()) {
        return result;
    }

    try {
        const auto j = nlohmann::json::parse(content);
        if (!j.is_object() || !j.contains("profiles") || !j["profiles"].is_array()) {
            return result;
        }
        for (const auto& item : j["profiles"]) {
            if (!item.is_object()) continue;
            if (!item.contains("name") || !item["name"].is_string()) continue;
            WorkspaceProfile prof;
            prof.name = Utf8ToWide(item["name"].get<std::string>());
            if (prof.name.empty()) continue;
            if (item.contains("session") && item["session"].is_object()) {
                prof.session = ParseSessionJson(item["session"]);
            }
            result.push_back(std::move(prof));
        }
    } catch (...) {
        return {};
    }
    return result;
}

bool SaveWorkspacesAtomic(const std::filesystem::path& path, const std::vector<WorkspaceProfile>& profiles) {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& p : profiles) {
        if (p.name.empty()) continue;
        arr.push_back({
            {"name", WideToUtf8(p.name)},
            {"session", SerializeSessionJson(p.session, false)},
        });
    }
    nlohmann::json j = {
        {"version", 1},
        {"profiles", std::move(arr)},
    };
    return WriteStringAtomic(path, j.dump(2) + "\n");
}

}  // namespace etab
