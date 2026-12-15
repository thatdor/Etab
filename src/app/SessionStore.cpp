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

}  // namespace

SessionState LoadSession(const std::filesystem::path& path) {
    SessionState state;
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return state;
    }

    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        return state;
    }

    std::ostringstream ss;
    ss << ifs.rdbuf();
    const std::string content = ss.str();
    if (content.empty()) {
        return state;
    }

    try {
        const auto j = nlohmann::json::parse(content);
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
        if (auto tit = j.find("tabs"); tit != j.end() && tit->is_array()) {
            for (const auto& item : *tit) {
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
                state.tabs.push_back(std::move(tab));
            }
        }
    } catch (...) {
        return SessionState{};
    }

    return state;
}

bool SaveSessionAtomic(const std::filesystem::path& path, const SessionState& state) {
    nlohmann::json tabsJson = nlohmann::json::array();
    for (const auto& tab : state.tabs) {
        tabsJson.push_back({
            {"path", WideToUtf8(tab.path)},
            {"pinned", tab.pinned},
        });
    }

    nlohmann::json j = {
        {"version", 1},
        {"active_index", state.active_index},
        {"tabs", std::move(tabsJson)},
    };
    if (state.window.valid) {
        j["window"] = {
            {"x", state.window.x},
            {"y", state.window.y},
            {"width", state.window.width},
            {"height", state.window.height},
            {"maximized", state.window.maximized},
        };
    }

    const std::string data = j.dump(2) + "\n";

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

}  // namespace etab
