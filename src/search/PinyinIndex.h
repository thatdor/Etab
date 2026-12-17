#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace etab {

struct PinyinText {
    std::wstring initials;
    std::wstring fullPinyin;
    std::vector<uint16_t> fullPosToCharIdx;
};

struct FuzzyMatchResult {
    int score = 0;
    std::vector<std::pair<size_t, size_t>> highlightRanges;
};

std::wstring BuildPinyinInitials(std::wstring_view text);
PinyinText BuildPinyinText(std::wstring_view text);

int ScoreFuzzyMatch(std::wstring_view queryLower,
                    std::wstring_view nameLower,
                    std::wstring_view initialsLower,
                    bool isFolder);

FuzzyMatchResult MatchWithHighlights(std::wstring_view queryLower,
                                     std::wstring_view nameLower,
                                     const PinyinText& pinyin,
                                     bool isFolder);

}  // namespace etab
