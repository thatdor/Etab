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

bool FindParentListRecursive(std::vector<BookmarkNode>& nodes,
                             const std::string& id,
                             std::vector<BookmarkNode>** outList,
                             size_t* outIndex) {
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (nodes[i].id == id) {
            *outList = &nodes;
            *outIndex = i;
            return true;
        }
        if (nodes[i].type == BookmarkNodeType::Folder &&
            FindParentListRecursive(nodes[i].children, id, outList, outIndex)) {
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

bool BookmarkModel::IsDescendantOrSelf(const std::string& ancestorId,
                                       const std::string& candidateId) const {
    if (ancestorId.empty() || candidateId.empty()) {
        return false;
    }
    if (ancestorId == candidateId) {
        return true;
    }
    const BookmarkNode* ancestor = FindNode(ancestorId);
    if (!ancestor || ancestor->type != BookmarkNodeType::Folder) {
        return false;
    }
    return FindNodeConstRecursive(ancestor->children, candidateId) != nullptr;
}

bool BookmarkModel::MoveNode(const std::string& nodeId,
                             const std::string& targetParentFolderId,
                             int targetIndex) {
    if (nodeId.empty()) {
        return false;
    }
    if (!targetParentFolderId.empty()) {
        if (IsDescendantOrSelf(nodeId, targetParentFolderId)) {
            return false;
        }
        const BookmarkNode* targetFolder = FindNode(targetParentFolderId);
        if (!targetFolder || targetFolder->type != BookmarkNodeType::Folder) {
            return false;
        }
    }

    std::vector<BookmarkNode>* sourceList = nullptr;
    size_t sourceIndex = 0;
    if (!FindParentListRecursive(m_roots, nodeId, &sourceList, &sourceIndex) || !sourceList) {
        return false;
    }

    std::vector<BookmarkNode>* checkTargetList = &m_roots;
    if (!targetParentFolderId.empty()) {
        BookmarkNode* tf = FindNode(targetParentFolderId);
        if (!tf || tf->type != BookmarkNodeType::Folder) {
            return false;
        }
        checkTargetList = &tf->children;
    }

    const int srcCount = static_cast<int>(sourceList->size());
    if (sourceList == checkTargetList) {
        int effTarget = (targetIndex < 0 || targetIndex > srcCount) ? srcCount : targetIndex;
        if (effTarget == static_cast<int>(sourceIndex) ||
            effTarget == static_cast<int>(sourceIndex) + 1) {
            return false;
        }
        if (static_cast<int>(sourceIndex) < effTarget) {
            --effTarget;
        }
        BookmarkNode moved = std::move((*sourceList)[sourceIndex]);
        sourceList->erase(sourceList->begin() + static_cast<ptrdiff_t>(sourceIndex));
        const int clamped = std::clamp(effTarget, 0, static_cast<int>(sourceList->size()));
        sourceList->insert(sourceList->begin() + clamped, std::move(moved));
        return true;
    }

    BookmarkNode moved = std::move((*sourceList)[sourceIndex]);
    sourceList->erase(sourceList->begin() + static_cast<ptrdiff_t>(sourceIndex));

    std::vector<BookmarkNode>* destList = &m_roots;
    if (!targetParentFolderId.empty()) {
        BookmarkNode* tf = FindNode(targetParentFolderId);
        if (!tf || tf->type != BookmarkNodeType::Folder) {
            m_roots.push_back(std::move(moved));
            return false;
        }
        destList = &tf->children;
    }

    const int destCount = static_cast<int>(destList->size());
    const int clamped = (targetIndex < 0 || targetIndex > destCount) ? destCount : targetIndex;
    destList->insert(destList->begin() + clamped, std::move(moved));
    return true;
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

std::filesystem::path BookmarkModel::DefaultOneCommanderFavoritesPath() {
    std::wstring localApp = GetKnownFolderPath(FOLDERID_LocalAppData);
    if (localApp.empty()) {
        return {};
    }
    return std::filesystem::path(localApp) / L"OneCommander" / L"Settings" / L"Favorites.json";
}

size_t BookmarkModel::ImportFromOneCommander(const std::filesystem::path& favoritesJsonPath,
                                             bool replaceExisting) {
    std::error_code ec;
    if (favoritesJsonPath.empty() || !std::filesystem::exists(favoritesJsonPath, ec)) {
        return 0;
    }

    std::ifstream ifs(favoritesJsonPath, std::ios::binary);
    if (!ifs.is_open()) {
        return 0;
    }

    std::ostringstream ss;
    ss << ifs.rdbuf();
    const std::string content = ss.str();
    if (content.empty()) {
        return 0;
    }

    nlohmann::json j;
    try {
        j = nlohmann::json::parse(content);
    } catch (...) {
        return 0;
    }
    if (!j.is_array()) {
        return 0;
    }

    if (replaceExisting) {
        m_roots.clear();
        m_nextId = 1;
    }

    auto findOrCreateProjectFolder = [&](const std::wstring& projectName) -> std::string {
        if (projectName.empty()) {
            return {};
        }
        for (const auto& root : m_roots) {
            if (root.type == BookmarkNodeType::Folder &&
                _wcsicmp(root.title.c_str(), projectName.c_str()) == 0) {
                return root.id;
            }
        }
        return AddFolder("", -1, projectName);
    };

    auto containerHasPath = [&](const std::string& folderId, const std::wstring& normPath) -> bool {
        const std::vector<BookmarkNode>* list = &m_roots;
        if (!folderId.empty()) {
            const BookmarkNode* folder = FindNode(folderId);
            if (!folder || folder->type != BookmarkNodeType::Folder) {
                return false;
            }
            list = &folder->children;
        }
        for (const auto& node : *list) {
            if (node.type == BookmarkNodeType::Bookmark &&
                NormalizePathForCompare(node.path) == normPath) {
                return true;
            }
        }
        return false;
    };

    size_t importedCount = 0;
    for (const auto& item : j) {
        if (!item.is_object()) {
            continue;
        }
        if (!item.contains("FullPath") || !item["FullPath"].is_string()) {
            continue;
        }

        std::wstring rawPath = Utf8ToWide(item["FullPath"].get<std::string>());
        if (rawPath.empty()) {
            continue;
        }

        std::wstring targetPath = rawPath;
        if (rawPath == L"\\") {
            targetPath = L"shell:MyComputerFolder";
        } else if (_wcsicmp(rawPath.c_str(), L"%RecycleBin%") == 0) {
            targetPath = L"shell:RecycleBinFolder";
        }

        std::wstring title;
        if (item.contains("Alias") && item["Alias"].is_string()) {
            title = Utf8ToWide(item["Alias"].get<std::string>());
        }
        if (title.empty()) {
            std::filesystem::path p(rawPath);
            title = p.filename().wstring();
            if (title.empty()) {
                title = rawPath;
            }
        }

        std::wstring projectName;
        if (item.contains("Project") && item["Project"].is_string()) {
            projectName = Utf8ToWide(item["Project"].get<std::string>());
        }

        const std::string folderId = findOrCreateProjectFolder(projectName);
        const std::wstring normTarget = NormalizePathForCompare(targetPath);
        if (containerHasPath(folderId, normTarget)) {
            continue;
        }

        AddBookmark(folderId, -1, std::move(title), std::move(targetPath));
        ++importedCount;
    }

    return importedCount;
}

}  // namespace etab
