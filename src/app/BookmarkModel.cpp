#include "app/BookmarkModel.h"

#include <windows.h>
#include <shlobj.h>
#include <nlohmann/json.hpp>
#include <wil/resource.h>

#include <algorithm>
#include <cwctype>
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

std::wstring NormalizePathForCompare(std::wstring_view path) {
    std::wstring out(path);
    for (auto& ch : out) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    while (out.size() > 3 && out.back() == L'\\') {
        out.pop_back();
    }
    return out;
}

BookmarkNode ParseNodeJson(const nlohmann::json& j) {
    BookmarkNode node;
    if (j.contains("id") && j["id"].is_string()) {
        node.id = j["id"].get<std::string>();
    }
    const std::string typeStr = (j.contains("type") && j["type"].is_string())
                                    ? j["type"].get<std::string>()
                                    : "bookmark";
    node.type = (typeStr == "folder") ? BookmarkNodeType::Folder : BookmarkNodeType::Bookmark;
    if (j.contains("title") && j["title"].is_string()) {
        node.title = Utf8ToWide(j["title"].get<std::string>());
    }
    if (j.contains("path") && j["path"].is_string()) {
        node.path = Utf8ToWide(j["path"].get<std::string>());
    }
    if (node.type == BookmarkNodeType::Folder && j.contains("children") && j["children"].is_array()) {
        for (const auto& child : j["children"]) {
            if (child.is_object()) {
                node.children.push_back(ParseNodeJson(child));
            }
        }
    }
    return node;
}

nlohmann::json SerializeNodeJson(const BookmarkNode& node) {
    nlohmann::json j = {
        {"id", node.id},
        {"type", node.type == BookmarkNodeType::Folder ? "folder" : "bookmark"},
        {"title", WideToUtf8(node.title)},
    };
    if (node.type == BookmarkNodeType::Folder) {
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& child : node.children) {
            arr.push_back(SerializeNodeJson(child));
        }
        j["children"] = std::move(arr);
    } else {
        j["path"] = WideToUtf8(node.path);
    }
    return j;
}

BookmarkNode* FindNodeRecursive(std::vector<BookmarkNode>& nodes, const std::string& id) {
    for (auto& n : nodes) {
        if (n.id == id) {
            return &n;
        }
        if (n.type == BookmarkNodeType::Folder) {
            if (auto* found = FindNodeRecursive(n.children, id)) {
                return found;
            }
        }
    }
    return nullptr;
}

const BookmarkNode* FindNodeConstRecursive(const std::vector<BookmarkNode>& nodes, const std::string& id) {
    for (const auto& n : nodes) {
        if (n.id == id) {
            return &n;
        }
        if (n.type == BookmarkNodeType::Folder) {
            if (auto* found = FindNodeConstRecursive(n.children, id)) {
                return found;
            }
        }
    }
    return nullptr;
}

bool DeleteNodeRecursive(std::vector<BookmarkNode>& nodes, const std::string& id) {
    for (auto it = nodes.begin(); it != nodes.end(); ++it) {
        if (it->id == id) {
            nodes.erase(it);
            return true;
        }
        if (it->type == BookmarkNodeType::Folder && DeleteNodeRecursive(it->children, id)) {
            return true;
        }
    }
    return false;
}

bool ContainsPathRecursive(const std::vector<BookmarkNode>& nodes, const std::wstring& normTarget) {
    for (const auto& n : nodes) {
        if (n.type == BookmarkNodeType::Bookmark) {
            if (NormalizePathForCompare(n.path) == normTarget) {
                return true;
            }
        } else if (ContainsPathRecursive(n.children, normTarget)) {
            return true;
        }
    }
    return false;
}

bool RemoveByPathRecursive(std::vector<BookmarkNode>& nodes, const std::wstring& normTarget) {
    bool removed = false;
    for (auto it = nodes.begin(); it != nodes.end();) {
        if (it->type == BookmarkNodeType::Bookmark && NormalizePathForCompare(it->path) == normTarget) {
            it = nodes.erase(it);
            removed = true;
        } else {
            if (it->type == BookmarkNodeType::Folder) {
                if (RemoveByPathRecursive(it->children, normTarget)) {
                    removed = true;
                }
            }
            ++it;
        }
    }
    return removed;
}

std::wstring GetKnownFolderPath(REFKNOWNFOLDERID rfid) {
    wil::unique_cotaskmem_string path;
    if (SUCCEEDED(SHGetKnownFolderPath(rfid, KF_FLAG_DEFAULT, nullptr, &path)) && path) {
        return std::wstring(path.get());
    }
    return {};
}

}  // namespace

std::string BookmarkModel::GenerateId(bool isFolder) {
    const uint64_t num = m_nextId++;
    char buf[32]{};
    snprintf(buf, sizeof(buf), "%c_%03llu", isFolder ? 'f' : 'b', static_cast<unsigned long long>(num));
    return std::string(buf);
}

void BookmarkModel::SyncNextIdFromTree(const std::vector<BookmarkNode>& nodes) {
    for (const auto& n : nodes) {
        if (n.id.size() > 2 && (n.id[1] == '_')) {
            try {
                const uint64_t val = std::stoull(n.id.substr(2));
                if (val >= m_nextId) {
                    m_nextId = val + 1;
                }
            } catch (...) {
            }
        }
        if (n.type == BookmarkNodeType::Folder) {
            SyncNextIdFromTree(n.children);
        }
    }
}

bool BookmarkModel::Load(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return false;
    }

    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        return false;
    }

    std::ostringstream ss;
    ss << ifs.rdbuf();
    const std::string content = ss.str();
    if (content.empty()) {
        return false;
    }

    try {
        const auto j = nlohmann::json::parse(content);
        if (!j.is_object() || !j.contains("roots") || !j["roots"].is_array()) {
            return false;
        }
        std::vector<BookmarkNode> parsed;
        for (const auto& item : j["roots"]) {
            if (item.is_object()) {
                parsed.push_back(ParseNodeJson(item));
            }
        }
        m_roots = std::move(parsed);
        m_nextId = 1;
        SyncNextIdFromTree(m_roots);
        return true;
    } catch (...) {
        return false;
    }
}

bool BookmarkModel::SaveAtomic(const std::filesystem::path& path) const {
    nlohmann::json rootsArr = nlohmann::json::array();
    for (const auto& node : m_roots) {
        rootsArr.push_back(SerializeNodeJson(node));
    }

    nlohmann::json j = {
        {"version", 1},
        {"roots", std::move(rootsArr)},
    };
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

void BookmarkModel::PopulateDefaults() {
    m_roots.clear();
    m_nextId = 1;

    struct DefaultEntry {
        const wchar_t* title;
        KNOWNFOLDERID folderId;
    } const defaults[] = {
        {L"桌面", FOLDERID_Desktop},
        {L"下载", FOLDERID_Downloads},
        {L"文档", FOLDERID_Documents},
    };

    for (const auto& entry : defaults) {
        std::wstring p = GetKnownFolderPath(entry.folderId);
        if (!p.empty()) {
            AddBookmark("", -1, entry.title, std::move(p));
        }
    }
    AddBookmark("", -1, L"C:\\", L"C:\\");
}

BookmarkNode* BookmarkModel::FindNode(const std::string& id) {
    return FindNodeRecursive(m_roots, id);
}

const BookmarkNode* BookmarkModel::FindNode(const std::string& id) const {
    return FindNodeConstRecursive(m_roots, id);
}

std::string BookmarkModel::AddBookmark(const std::string& parentFolderId,
                                       int insertIndex,
                                       std::wstring title,
                                       std::wstring path) {
    BookmarkNode node;
    node.id = GenerateId(false);
    node.type = BookmarkNodeType::Bookmark;
    node.title = std::move(title);
    node.path = std::move(path);

    std::vector<BookmarkNode>* targetList = &m_roots;
    if (!parentFolderId.empty()) {
        BookmarkNode* parent = FindNode(parentFolderId);
        if (!parent || parent->type != BookmarkNodeType::Folder) {
            return {};
        }
        targetList = &parent->children;
    }

    const int count = static_cast<int>(targetList->size());
    const int idx = (insertIndex < 0 || insertIndex > count) ? count : insertIndex;
    const std::string id = node.id;
    targetList->insert(targetList->begin() + idx, std::move(node));
    return id;
}

std::string BookmarkModel::AddFolder(const std::string& parentFolderId,
                                     int insertIndex,
                                     std::wstring title) {
    BookmarkNode node;
    node.id = GenerateId(true);
    node.type = BookmarkNodeType::Folder;
    node.title = std::move(title);

    std::vector<BookmarkNode>* targetList = &m_roots;
    if (!parentFolderId.empty()) {
        BookmarkNode* parent = FindNode(parentFolderId);
        if (!parent || parent->type != BookmarkNodeType::Folder) {
            return {};
        }
        targetList = &parent->children;
    }

    const int count = static_cast<int>(targetList->size());
    const int idx = (insertIndex < 0 || insertIndex > count) ? count : insertIndex;
    const std::string id = node.id;
    targetList->insert(targetList->begin() + idx, std::move(node));
    return id;
}

bool BookmarkModel::RenameNode(const std::string& id, std::wstring newTitle) {
    BookmarkNode* node = FindNode(id);
    if (!node || newTitle.empty()) {
        return false;
    }
    node->title = std::move(newTitle);
    return true;
}

bool BookmarkModel::UpdateBookmark(const std::string& id, std::wstring newTitle, std::wstring newPath) {
    BookmarkNode* node = FindNode(id);
    if (!node || node->type != BookmarkNodeType::Bookmark || newTitle.empty() || newPath.empty()) {
        return false;
    }
    node->title = std::move(newTitle);
    node->path = std::move(newPath);
    return true;
}

bool BookmarkModel::DeleteNode(const std::string& id) {
    return DeleteNodeRecursive(m_roots, id);
}

bool BookmarkModel::ContainsPath(std::wstring_view path) const {
    if (path.empty()) {
        return false;
    }
    return ContainsPathRecursive(m_roots, NormalizePathForCompare(path));
}

bool BookmarkModel::RemoveByPath(std::wstring_view path) {
    if (path.empty()) {
        return false;
    }
    return RemoveByPathRecursive(m_roots, NormalizePathForCompare(path));
}

}  // namespace etab
