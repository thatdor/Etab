#include "app/AtomicFile.h"

#include <windows.h>
#include <wil/resource.h>

#include <atomic>
#include <fstream>
#include <sstream>

namespace etab {
namespace {

std::atomic<uint64_t> g_tmpSeq{0};

}  // namespace

bool ReadFileToString(const std::filesystem::path& path, std::string* out) {
    if (!out) {
        return false;
    }
    out->clear();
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
    *out = ss.str();
    return true;
}

bool WriteStringAtomic(const std::filesystem::path& path, std::string_view data) {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }

    const uint64_t seq = g_tmpSeq.fetch_add(1, std::memory_order_relaxed) + 1;
    const std::filesystem::path tmpPath(
        path.wstring() + L".tmp." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(seq));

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

    size_t offset = 0;
    while (offset < data.size()) {
        const size_t remaining = data.size() - offset;
        const DWORD chunk = static_cast<DWORD>(remaining > (1u << 24) ? (1u << 24) : remaining);
        DWORD written = 0;
        if (!WriteFile(hFile.get(), data.data() + offset, chunk, &written, nullptr) || written == 0) {
            hFile.reset();
            DeleteFileW(tmpPath.c_str());
            return false;
        }
        offset += written;
    }

    if (!FlushFileBuffers(hFile.get())) {
        hFile.reset();
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    hFile.reset();

    static constexpr DWORD kBackoffMs[] = {10, 20, 40, 60, 80};
    for (int attempt = 0; attempt <= 5; ++attempt) {
        if (MoveFileExW(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            return true;
        }
        const DWORD err = GetLastError();
        if (attempt < 5 && (err == ERROR_ACCESS_DENIED || err == ERROR_SHARING_VIOLATION)) {
            Sleep(kBackoffMs[attempt]);
            continue;
        }
        break;
    }

    DeleteFileW(tmpPath.c_str());
    return false;
}

void BackupCorruptFile(const std::filesystem::path& path) {
    if (path.empty()) {
        return;
    }
    const std::filesystem::path backupPath(path.wstring() + L".corrupt");
    CopyFileW(path.c_str(), backupPath.c_str(), FALSE);
}

}  // namespace etab
