#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace etab {

enum class BookmarkNodeType {
    Bookmark,
    Folder,
};

struct BookmarkNode {
    std::string id;
    BookmarkNodeType type = BookmarkNodeType::Bookmark;
    std::wstring title;
    std::wstring path;
    std::vector<BookmarkNode> children;
};

class BookmarkModel {
public:
    bool Load(const std::filesystem::path& path);
    bool SaveAtomic(const std::filesystem::path& path) const;
    void PopulateDefaults();

    const std::vector<BookmarkNode>& Roots() const noexcept { return m_roots; }
    std::vector<BookmarkNode>& MutableRoots() noexcept { return m_roots; }

    BookmarkNode* FindNode(const std::string& id);
    const BookmarkNode* FindNode(const std::string& id) const;

    std::string AddBookmark(const std::string& parentFolderId,
                            int insertIndex,
                            std::wstring title,
                            std::wstring path);
    std::string AddFolder(const std::string& parentFolderId,
                          int insertIndex,
                          std::wstring title);

    bool RenameNode(const std::string& id, std::wstring newTitle);
    bool UpdateBookmark(const std::string& id, std::wstring newTitle, std::wstring newPath);
    bool DeleteNode(const std::string& id);
    bool IsDescendantOrSelf(const std::string& ancestorId, const std::string& candidateId) const;
    bool MoveNode(const std::string& nodeId, const std::string& targetParentFolderId, int targetIndex);

    bool ContainsPath(std::wstring_view path) const;
    bool RemoveByPath(std::wstring_view path);

    static std::filesystem::path DefaultOneCommanderFavoritesPath();
    size_t ImportFromOneCommander(const std::filesystem::path& favoritesJsonPath,
                                  bool replaceExisting = false);

private:
    std::string GenerateId(bool isFolder);
    void SyncNextIdFromTree(const std::vector<BookmarkNode>& nodes);

    std::vector<BookmarkNode> m_roots;
    uint64_t m_nextId = 1;
};

}  // namespace etab
