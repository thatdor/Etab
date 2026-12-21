#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace etab {

bool ReadFileToString(const std::filesystem::path& path, std::string* out);
bool WriteStringAtomic(const std::filesystem::path& path, std::string_view data);
void BackupCorruptFile(const std::filesystem::path& path);

}  // namespace etab
