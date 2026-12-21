#include "search/PinyinIndex.h"

#include <windows.h>

#include <algorithm>
#include <cwctype>
#include <iterator>

namespace etab {
namespace {

struct Gb2312Syllable {
    uint16_t minCode;
    const char* pinyin;
};

constexpr Gb2312Syllable kGb2312Syllables[] = {
    {0xB0A1, "a"}, {0xB0A5, "ai"}, {0xB0B2, "an"}, {0xB0B9, "ang"}, {0xB0BC, "ao"}, {0xB0CB, "ba"}, {0xB0D7, "bai"}, {0xB0E0, "ban"},
    {0xB0EF, "bang"}, {0xB0FC, "bao"}, {0xB1AD, "bei"}, {0xB1BE, "ben"}, {0xB1C0, "beng"}, {0xB1C6, "bi"}, {0xB1DF, "bian"}, {0xB1EA, "biao"},
    {0xB1EF, "bie"}, {0xB1F6, "bin"}, {0xB1F9, "bing"}, {0xB2A6, "bo"}, {0xB2BB, "bu"}, {0xB2C1, "ca"}, {0xB2C2, "cai"}, {0xB2CD, "can"},
    {0xB2D6, "cang"}, {0xB2D9, "cao"}, {0xB2E1, "ce"}, {0xB2E3, "ceng"}, {0xB2E5, "cha"}, {0xB2F0, "chai"}, {0xB2F3, "chan"}, {0xB2FD, "chang"},
    {0xB3AD, "chao"}, {0xB3B5, "che"}, {0xB3BC, "chen"}, {0xB3C9, "cheng"}, {0xB3D4, "chi"}, {0xB3E5, "chong"}, {0xB3E9, "chou"}, {0xB3F6, "chu"},
    {0xB4A7, "chuai"}, {0xB4A8, "chuan"}, {0xB4AF, "chuang"}, {0xB4B5, "chui"}, {0xB4BA, "chun"}, {0xB4C1, "chuo"}, {0xB4CA, "ci"}, {0xB4D3, "cong"},
    {0xB4D5, "cou"}, {0xB4D6, "cu"}, {0xB4DC, "cuan"}, {0xB4DF, "cui"}, {0xB4E5, "cun"}, {0xB4EA, "cuo"}, {0xB4EE, "da"}, {0xB4F4, "dai"},
    {0xB5A4, "dan"}, {0xB5B1, "dang"}, {0xB5B6, "dao"}, {0xB5C3, "de"}, {0xB5C6, "deng"}, {0xB5CD, "di"}, {0xB5DF, "dian"}, {0xB5F1, "diao"},
    {0xB5F9, "die"}, {0xB6A1, "ding"}, {0xB6AA, "diu"}, {0xB6AB, "dong"}, {0xB6B5, "dou"}, {0xB6BC, "du"}, {0xB6CB, "duan"}, {0xB6D1, "dui"},
    {0xB6D8, "dun"}, {0xB6E0, "duo"}, {0xB6EC, "e"}, {0xB6F7, "en"}, {0xB6F9, "er"}, {0xB7A2, "fa"}, {0xB7AB, "fan"}, {0xB7BD, "fang"},
    {0xB7C9, "fei"}, {0xB7D6, "fen"}, {0xB7E1, "feng"}, {0xB7F0, "fo"}, {0xB7F1, "fou"}, {0xB7F2, "fu"}, {0xB8C2, "ga"}, {0xB8C3, "gai"},
    {0xB8C9, "gan"}, {0xB8D4, "gang"}, {0xB8DF, "gao"}, {0xB8EA, "ge"}, {0xB8F8, "gei"}, {0xB8F9, "gen"}, {0xB8FC, "geng"}, {0xB9A4, "gong"},
    {0xB9B4, "gou"}, {0xB9C0, "gu"}, {0xB9CF, "gua"}, {0xB9D4, "guai"}, {0xB9D8, "guan"}, {0xB9E2, "guang"}, {0xB9E9, "gui"}, {0xB9F5, "gun"},
    {0xB9F9, "guo"}, {0xB9FE, "ha"}, {0xBAA2, "hai"}, {0xBAA8, "han"}, {0xBABB, "hang"}, {0xBAC0, "hao"}, {0xBAC7, "he"}, {0xBADA, "hei"},
    {0xBADB, "hen"}, {0xBAE0, "heng"}, {0xBAE5, "hong"}, {0xBAEE, "hou"}, {0xBAF5, "hu"}, {0xBBA8, "hua"}, {0xBBB3, "huai"}, {0xBBB6, "huan"},
    {0xBBC4, "huang"}, {0xBBD2, "hui"}, {0xBBE8, "hun"}, {0xBBED, "huo"}, {0xBBF7, "ji"}, {0xBCD2, "jia"}, {0xBCE1, "jian"}, {0xBDAD, "jiang"},
    {0xBDBB, "jiao"}, {0xBDD7, "jie"}, {0xBDED, "jin"}, {0xBEA9, "jing"}, {0xBEBC, "jiong"}, {0xBEC0, "jiu"}, {0xBED3, "ju"}, {0xBEE8, "juan"},
    {0xBEF6, "jue"}, {0xBEFC, "jun"}, {0xBFA6, "ka"}, {0xBFAA, "kai"}, {0xBFAF, "kan"}, {0xBFB5, "kang"}, {0xBFBC, "kao"}, {0xBFC2, "ke"},
    {0xBFCF, "ken"}, {0xBFD3, "keng"}, {0xBFD5, "kong"}, {0xBFD9, "kou"}, {0xBFDD, "ku"}, {0xBFE4, "kua"}, {0xBFE9, "kuai"}, {0xBFED, "kuan"},
    {0xBFF0, "kuang"}, {0xBFF7, "kui"}, {0xC0A5, "kun"}, {0xC0A9, "kuo"}, {0xC0AC, "la"}, {0xC0B4, "lai"}, {0xC0BC, "lan"}, {0xC0C9, "lang"},
    {0xC0CC, "lao"}, {0xC0D5, "le"}, {0xC0D7, "lei"}, {0xC0E2, "leng"}, {0xC0E5, "li"}, {0xC1A9, "lia"}, {0xC1AC, "lian"}, {0xC1BC, "liang"},
    {0xC1C3, "liao"}, {0xC1D0, "lie"}, {0xC1D6, "lin"}, {0xC1E6, "ling"}, {0xC1EF, "liu"}, {0xC1FA, "long"}, {0xC2A5, "lou"}, {0xC2AC, "lu"},
    {0xC2BF, "lv"}, {0xC2CE, "luan"}, {0xC2D3, "lue"}, {0xC2D5, "lun"}, {0xC2DE, "luo"}, {0xC2E8, "ma"}, {0xC2F1, "mai"}, {0xC2F9, "man"},
    {0xC3A6, "mang"}, {0xC3A8, "mao"}, {0xC3B4, "me"}, {0xC3BC, "mei"}, {0xC3C5, "men"}, {0xC3C8, "meng"}, {0xC3D7, "mi"}, {0xC3DE, "mian"},
    {0xC3E7, "miao"}, {0xC3F0, "mie"}, {0xC3F1, "min"}, {0xC3FB, "ming"}, {0xC3FD, "miu"}, {0xC3FE, "mo"}, {0xC4B1, "mou"}, {0xC4B8, "mu"},
    {0xC4C3, "na"}, {0xC4CB, "nai"}, {0xC4CF, "nan"}, {0xC4D2, "nang"}, {0xC4D3, "nao"}, {0xC4D8, "ne"}, {0xC4DA, "nei"}, {0xC4DB, "nen"},
    {0xC4DC, "neng"}, {0xC4DD, "ni"}, {0xC4EA, "nian"}, {0xC4EF, "niang"}, {0xC4F1, "niao"}, {0xC4F3, "nie"}, {0xC4FA, "nin"}, {0xC4FE, "ning"},
    {0xC5A3, "niu"}, {0xC5A9, "nong"}, {0xC5AB, "nu"}, {0xC5AE, "nv"}, {0xC5AF, "nuan"}, {0xC5B0, "nue"}, {0xC5B2, "nuo"}, {0xC5B6, "o"},
    {0xC5B7, "ou"}, {0xC5BE, "pa"}, {0xC5C4, "pai"}, {0xC5CB, "pan"}, {0xC5D3, "pang"}, {0xC5D7, "pao"}, {0xC5DE, "pei"}, {0xC5E8, "pen"},
    {0xC5F3, "peng"}, {0xC5FA, "pi"}, {0xC6AB, "pian"}, {0xC6AE, "piao"}, {0xC6B2, "pie"}, {0xC6B4, "pin"}, {0xC6BD, "ping"}, {0xC6C2, "po"},
    {0xC6CA, "pou"}, {0xC6CB, "pu"}, {0xC6DF, "qi"}, {0xC6FE, "qia"}, {0xC7A7, "qian"}, {0xC7B9, "qiang"}, {0xC7C4, "qiao"}, {0xC7D0, "qie"},
    {0xC7D5, "qin"}, {0xC7E0, "qing"}, {0xC7EE, "qiong"}, {0xC7F0, "qiu"}, {0xC7F8, "qu"}, {0xC8A6, "quan"}, {0xC8B1, "que"}, {0xC8BA, "qun"},
    {0xC8BB, "ran"}, {0xC8C3, "rang"}, {0xC8C4, "rao"}, {0xC8C7, "re"}, {0xC8CB, "ren"}, {0xC8D3, "reng"}, {0xC8D5, "ri"}, {0xC8D9, "rong"},
    {0xC8E1, "rou"}, {0xC8E7, "ru"}, {0xC8ED, "ruan"}, {0xC8EF, "rui"}, {0xC8F2, "run"}, {0xC8F4, "ruo"}, {0xC8F6, "sa"}, {0xC8F9, "sai"},
    {0xC8FD, "san"}, {0xC9A3, "sang"}, {0xC9A8, "sao"}, {0xC9AB, "se"}, {0xC9AD, "sen"}, {0xC9AE, "seng"}, {0xC9B1, "sha"}, {0xC9B8, "shai"},
    {0xC9BD, "shan"}, {0xC9CB, "shang"}, {0xC9D5, "shao"}, {0xC9DD, "she"}, {0xC9EA, "shen"}, {0xC9FD, "sheng"}, {0xCAAC, "shi"}, {0xCAD5, "shou"},
    {0xCAE9, "shu"}, {0xCBA2, "shua"}, {0xCBA5, "shuai"}, {0xCBA8, "shuan"}, {0xCBAB, "shuang"}, {0xCBAD, "shui"}, {0xCBB1, "shun"}, {0xCBB5, "shuo"},
    {0xCBBF, "si"}, {0xCBC9, "song"}, {0xCBD1, "sou"}, {0xCBD5, "su"}, {0xCBE1, "suan"}, {0xCBE4, "sui"}, {0xCBEF, "sun"}, {0xCBF4, "suo"},
    {0xCBFB, "ta"}, {0xCCA5, "tai"}, {0xCCAE, "tan"}, {0xCCC0, "tang"}, {0xCCCE, "tao"}, {0xCCD8, "te"}, {0xCCDA, "teng"}, {0xCCDE, "ti"},
    {0xCCEC, "tian"}, {0xCCF4, "tiao"}, {0xCCF9, "tie"}, {0xCCFC, "ting"}, {0xCDA8, "tong"}, {0xCDB5, "tou"}, {0xCDBB, "tu"}, {0xCDC4, "tuan"},
    {0xCDC6, "tui"}, {0xCDCC, "tun"}, {0xCDCF, "tuo"}, {0xCDDA, "wa"}, {0xCDE1, "wai"}, {0xCDE4, "wan"}, {0xCDF4, "wang"}, {0xCEA3, "wei"},
    {0xCEC2, "wen"}, {0xCECC, "weng"}, {0xCED1, "wo"}, {0xCEDA, "wu"}, {0xCFA6, "xi"}, {0xCFB9, "xia"}, {0xCFC9, "xian"}, {0xCFE7, "xiang"},
    {0xCFFB, "xiao"}, {0xD0A9, "xie"}, {0xD0C4, "xin"}, {0xD0C7, "xing"}, {0xD0D7, "xiong"}, {0xD0DD, "xiu"}, {0xD0EB, "xu"}, {0xD0FB, "xuan"},
    {0xD1A5, "xue"}, {0xD1AC, "xun"}, {0xD1B9, "ya"}, {0xD1CC, "yan"}, {0xD1EB, "yang"}, {0xD1FC, "yao"}, {0xD2AC, "ye"}, {0xD2BB, "yi"},
    {0xD2F2, "yin"}, {0xD3A2, "ying"}, {0xD3B4, "yo"}, {0xD3B5, "yong"}, {0xD3C5, "you"}, {0xD3D8, "yu"}, {0xD4A9, "yuan"}, {0xD4BB, "yue"},
    {0xD4CE, "yun"}, {0xD4D1, "za"}, {0xD4D6, "zai"}, {0xD4DB, "zan"}, {0xD4DF, "zang"}, {0xD4E2, "zao"}, {0xD4F0, "ze"}, {0xD4F4, "zei"},
    {0xD4F5, "zen"}, {0xD4F6, "zeng"}, {0xD4FA, "zha"}, {0xD5AA, "zhai"}, {0xD5B4, "zhan"}, {0xD5C5, "zhang"}, {0xD5D0, "zhao"}, {0xD5DA, "zhe"},
    {0xD5E6, "zhen"}, {0xD5F9, "zheng"}, {0xD6AE, "zhi"}, {0xD6D0, "zhong"}, {0xD6DD, "zhou"}, {0xD6EC, "zhu"}, {0xD7A5, "zhua"}, {0xD7A7, "zhuai"},
    {0xD7A8, "zhuan"}, {0xD7B0, "zhuang"}, {0xD7B7, "zhui"}, {0xD7BB, "zhun"}, {0xD7C0, "zhuo"}, {0xD7CA, "zi"}, {0xD7DA, "zong"}, {0xD7DE, "zou"},
    {0xD7E2, "zu"}, {0xD7EA, "zuan"}, {0xD7ED, "zui"}, {0xD7F0, "zun"}, {0xD7F6, "zuo"},
};

struct SupplementalCharPinyin {
    wchar_t ch;
    const char* pinyin;
};

constexpr SupplementalCharPinyin kSupplementalPinyin[] = {
    {L'〇', "ling"}, {L'哒', "da"}, {L'啰', "luo"}, {L'喵', "miao"}, {L'嗨', "hai"},
    {L'嗯', "en"}, {L'嘛', "ma"}, {L'噗', "pu"}, {L'垚', "yao"}, {L'奕', "yi"},
    {L'婷', "ting"}, {L'宸', "chen"}, {L'岚', "lan"}, {L'怡', "yi"}, {L'悠', "you"},
    {L'悦', "yue"}, {L'撸', "lu"}, {L'旻', "min"}, {L'昊', "hao"}, {L'昱', "yu"},
    {L'晏', "yan"}, {L'晖', "hui"}, {L'晟', "sheng"}, {L'曜', "yao"}, {L'曦', "xi"},
    {L'桢', "zhen"}, {L'桦', "hua"}, {L'梓', "zi"}, {L'楠', "nan"}, {L'歆', "xin"},
    {L'汐', "xi"}, {L'沐', "mu"}, {L'沛', "pei"}, {L'泽', "ze"}, {L'涵', "han"},
    {L'淼', "miao"}, {L'渲', "xuan"}, {L'湛', "zhan"}, {L'潇', "xiao"}, {L'澈', "che"},
    {L'瀚', "han"}, {L'灏', "hao"}, {L'炖', "dun"}, {L'炫', "xuan"}, {L'烁', "shuo"},
    {L'烨', "ye"}, {L'焖', "men"}, {L'焗', "ju"}, {L'焱', "yan"}, {L'煊', "xuan"},
    {L'煜', "yu"}, {L'煲', "bao"}, {L'熙', "xi"}, {L'熠', "yi"}, {L'玥', "yue"},
    {L'珺', "jun"}, {L'琛', "chen"}, {L'琦', "qi"}, {L'琪', "qi"}, {L'瑄', "xuan"},
    {L'瑛', "ying"}, {L'瑜', "yu"}, {L'瑞', "rui"}, {L'瑶', "yao"}, {L'瑾', "jin"},
    {L'璇', "xuan"}, {L'璐', "lu"}, {L'璟', "jing"}, {L'皓', "hao"}, {L'睿', "rui"},
    {L'祎', "yi"}, {L'笙', "sheng"}, {L'筱', "xiao"}, {L'茗', "ming"}, {L'菲', "fei"},
    {L'萱', "xuan"}, {L'薇', "wei"}, {L'诺', "nuo"}, {L'轩', "xuan"}, {L'鑫', "xin"},
    {L'铭', "ming"}, {L'锋', "feng"}, {L'锐', "rui"}, {L'锦', "jin"}, {L'雯', "wen"},
    {L'鸿', "hong"}, {L'鹏', "peng"}, {L'鹤', "he"}, {L'麟', "lin"}, {L'黛', "dai"},
};

constexpr bool IsSupplementalPinyinSorted() noexcept {
    for (size_t i = 1; i < std::size(kSupplementalPinyin); ++i) {
        if (!(kSupplementalPinyin[i - 1].ch < kSupplementalPinyin[i].ch)) {
            return false;
        }
    }
    return true;
}
static_assert(IsSupplementalPinyinSorted(), "kSupplementalPinyin must be sorted by wchar_t code point");

const char* LookupCharPinyin(wchar_t ch) noexcept {
    auto supIt = std::lower_bound(
        std::begin(kSupplementalPinyin),
        std::end(kSupplementalPinyin),
        ch,
        [](const SupplementalCharPinyin& entry, wchar_t val) { return entry.ch < val; });
    if (supIt != std::end(kSupplementalPinyin) && supIt->ch == ch) {
        return supIt->pinyin;
    }
    if (ch < 0x4E00 || ch > 0x9FFF) {
        return nullptr;
    }

    char gb[4]{};
    const int bytes = WideCharToMultiByte(936, 0, &ch, 1, gb, sizeof(gb), nullptr, nullptr);
    if (bytes != 2) {
        return nullptr;
    }
    const uint16_t code =
        (static_cast<uint16_t>(static_cast<uint8_t>(gb[0])) << 8) |
        static_cast<uint16_t>(static_cast<uint8_t>(gb[1]));
    if (code < 0xB0A1 || code > 0xD7F9) {
        return nullptr;
    }

    auto it = std::upper_bound(
        std::begin(kGb2312Syllables),
        std::end(kGb2312Syllables),
        code,
        [](uint16_t val, const Gb2312Syllable& entry) { return val < entry.minCode; });
    if (it == std::begin(kGb2312Syllables)) {
        return nullptr;
    }
    --it;
    return it->pinyin;
}

std::wstring ToSimplified(std::wstring_view text) {
    if (text.empty()) {
        return {};
    }
    const int needed = LCMapStringEx(
        L"zh-CN",
        LCMAP_SIMPLIFIED_CHINESE,
        text.data(),
        static_cast<int>(text.size()),
        nullptr,
        0,
        nullptr,
        nullptr,
        0);
    if (needed <= 0) {
        return std::wstring(text);
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    const int written = LCMapStringEx(
        L"zh-CN",
        LCMAP_SIMPLIFIED_CHINESE,
        text.data(),
        static_cast<int>(text.size()),
        out.data(),
        needed,
        nullptr,
        nullptr,
        0);
    if (written <= 0) {
        return std::wstring(text);
    }
    out.resize(static_cast<size_t>(written));
    return out;
}

bool IsBoundaryChar(wchar_t ch) noexcept {
    return ch == L' ' || ch == L'_' || ch == L'-' || ch == L'.' ||
           ch == L'(' || ch == L'[' || ch == L'/' || ch == L'\\';
}

struct TokenMatchInfo {
    int score = 0;
    std::vector<std::pair<size_t, size_t>> ranges;
};

TokenMatchInfo MatchSingleTarget(std::wstring_view token, std::wstring_view target) {
    TokenMatchInfo res;
    if (token.empty()) {
        res.score = 1;
        return res;
    }

    const size_t pos = target.find(token);
    if (pos != std::wstring_view::npos) {
        if (pos == 0) {
            res.score = 1000;
        } else if (IsBoundaryChar(target[pos - 1])) {
            res.score = 700 - static_cast<int>(std::min<size_t>(pos, 200));
        } else {
            res.score = 500 - static_cast<int>(std::min<size_t>(pos, 300));
        }
        res.ranges.emplace_back(pos, pos + token.size());
        return res;
    }

    // Ordered subsequence match
    size_t ti = 0;
    size_t firstIdx = std::wstring_view::npos;
    size_t lastIdx = 0;
    std::vector<size_t> matchedPositions;
    matchedPositions.reserve(token.size());
    for (size_t i = 0; i < target.size() && ti < token.size(); ++i) {
        if (target[i] == token[ti]) {
            if (firstIdx == std::wstring_view::npos) {
                firstIdx = i;
            }
            lastIdx = i;
            matchedPositions.push_back(i);
            ++ti;
        }
    }
    if (ti == token.size() && firstIdx != std::wstring_view::npos) {
        const size_t span = lastIdx - firstIdx + 1;
        res.score = 250 - static_cast<int>(std::min<size_t>(span, 200));
        for (size_t p : matchedPositions) {
            if (!res.ranges.empty() && res.ranges.back().second == p) {
                res.ranges.back().second = p + 1;
            } else {
                res.ranges.emplace_back(p, p + 1);
            }
        }
    }
    return res;
}

void MergeRanges(std::vector<std::pair<size_t, size_t>>& ranges) {
    if (ranges.size() <= 1) {
        return;
    }
    std::sort(ranges.begin(), ranges.end());
    std::vector<std::pair<size_t, size_t>> merged;
    merged.reserve(ranges.size());
    for (const auto& r : ranges) {
        if (r.first >= r.second) continue;
        if (merged.empty() || r.first > merged.back().second) {
            merged.push_back(r);
        } else {
            merged.back().second = std::max(merged.back().second, r.second);
        }
    }
    ranges = std::move(merged);
}

}  // namespace

std::wstring BuildPinyinInitials(std::wstring_view text) {
    return BuildPinyinText(text).initials;
}

PinyinText BuildPinyinText(std::wstring_view text) {
    PinyinText out;
    bool hasNonAscii = false;
    for (wchar_t ch : text) {
        if (ch >= 0x80) {
            hasNonAscii = true;
            break;
        }
    }

    if (!hasNonAscii) {
        const size_t n = text.size();
        out.initials.reserve(n);
        out.fullPinyin.reserve(n);
        out.fullPosToCharIdx.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            const wchar_t orig = text[i];
            const wchar_t lower = (orig >= L'A' && orig <= L'Z')
                                      ? static_cast<wchar_t>(orig + (L'a' - L'A'))
                                      : orig;
            out.initials.push_back(lower);
            out.fullPinyin.push_back(lower);
            out.fullPosToCharIdx.push_back(static_cast<uint16_t>(i));
        }
        return out;
    }

    out.initials.reserve(text.size());
    out.fullPinyin.reserve(text.size() * 3);
    out.fullPosToCharIdx.reserve(text.size() * 3);

    const std::wstring simplified = ToSimplified(text);
    const size_t n = std::min(text.size(), simplified.size());

    for (size_t i = 0; i < n; ++i) {
        const wchar_t orig = text[i];
        const wchar_t simp = simplified[i];
        if (orig < 0x80) {
            const wchar_t lower = (orig >= L'A' && orig <= L'Z')
                                      ? static_cast<wchar_t>(orig + (L'a' - L'A'))
                                      : orig;
            out.initials.push_back(lower);
            out.fullPinyin.push_back(lower);
            out.fullPosToCharIdx.push_back(static_cast<uint16_t>(i));
            continue;
        }

        const char* py = LookupCharPinyin(simp);
        if (!py && orig != simp) {
            py = LookupCharPinyin(orig);
        }
        if (py && py[0] != '\0') {
            out.initials.push_back(static_cast<wchar_t>(py[0]));
            for (const char* p = py; *p != '\0'; ++p) {
                out.fullPinyin.push_back(static_cast<wchar_t>(*p));
                out.fullPosToCharIdx.push_back(static_cast<uint16_t>(i));
            }
        } else {
            const wchar_t lower = static_cast<wchar_t>(std::towlower(orig));
            out.initials.push_back(lower);
            out.fullPinyin.push_back(lower);
            out.fullPosToCharIdx.push_back(static_cast<uint16_t>(i));
        }
    }

    return out;
}

int ScoreFuzzyMatch(std::wstring_view queryLower,
                    std::wstring_view nameLower,
                    std::wstring_view initialsLower,
                    bool isFolder) {
    size_t start = 0;
    while (start < queryLower.size() && std::iswspace(queryLower[start])) {
        ++start;
    }
    size_t end = queryLower.size();
    while (end > start && std::iswspace(queryLower[end - 1])) {
        --end;
    }
    if (start >= end) {
        return isFolder ? 2 : 1;
    }

    int totalScore = 0;
    size_t i = start;
    while (i < end) {
        while (i < end && std::iswspace(queryLower[i])) {
            ++i;
        }
        if (i >= end) break;
        size_t j = i;
        while (j < end && !std::iswspace(queryLower[j])) {
            ++j;
        }
        const std::wstring_view token = queryLower.substr(i, j - i);
        const int nameScore = MatchSingleTarget(token, nameLower).score;
        const int initScore = initialsLower.empty() ? 0 : MatchSingleTarget(token, initialsLower).score;
        const int best = std::max(nameScore, initScore > 0 ? initScore - 10 : 0);
        if (best <= 0) {
            return 0;
        }
        totalScore += best;
        i = j;
    }

    totalScore += isFolder ? 8 : 0;
    totalScore -= static_cast<int>(std::min<size_t>(nameLower.size(), 60)) / 4;
    return std::max(1, totalScore);
}

FuzzyMatchResult MatchWithHighlights(std::wstring_view queryLower,
                                     std::wstring_view nameLower,
                                     const PinyinText& pinyin,
                                     bool isFolder) {
    FuzzyMatchResult result;
    size_t start = 0;
    while (start < queryLower.size() && std::iswspace(queryLower[start])) {
        ++start;
    }
    size_t end = queryLower.size();
    while (end > start && std::iswspace(queryLower[end - 1])) {
        --end;
    }
    if (start >= end) {
        result.score = isFolder ? 2 : 1;
        return result;
    }

    int totalScore = 0;
    size_t i = start;
    while (i < end) {
        while (i < end && std::iswspace(queryLower[i])) {
            ++i;
        }
        if (i >= end) break;
        size_t j = i;
        while (j < end && !std::iswspace(queryLower[j])) {
            ++j;
        }
        const std::wstring_view token = queryLower.substr(i, j - i);

        TokenMatchInfo bestMatch = MatchSingleTarget(token, nameLower);
        int bestScore = bestMatch.score;
        std::vector<std::pair<size_t, size_t>> bestRanges = std::move(bestMatch.ranges);

        if (!pinyin.initials.empty()) {
            TokenMatchInfo initMatch = MatchSingleTarget(token, pinyin.initials);
            const int adjusted = (initMatch.score > 0) ? (initMatch.score - 10) : 0;
            if (adjusted > bestScore) {
                bestScore = adjusted;
                bestRanges = std::move(initMatch.ranges);
            }
        }

        if (!pinyin.fullPinyin.empty() && token.size() >= 2) {
            const size_t pos = pinyin.fullPinyin.find(token);
            if (pos != std::wstring_view::npos &&
                pos + token.size() <= pinyin.fullPosToCharIdx.size()) {
                // Check syllable-aligned or prefix match
                const bool atStart = (pos == 0);
                const bool syllableBoundary =
                    atStart ||
                    (pinyin.fullPosToCharIdx[pos] != pinyin.fullPosToCharIdx[pos - 1]);
                const int fullScore = atStart ? 960 : (syllableBoundary ? 680 : 420);
                if (fullScore > bestScore) {
                    bestScore = fullScore;
                    bestRanges.clear();
                    const size_t firstChar = pinyin.fullPosToCharIdx[pos];
                    const size_t lastChar = pinyin.fullPosToCharIdx[pos + token.size() - 1];
                    bestRanges.emplace_back(firstChar, lastChar + 1);
                }
            }
        }

        if (bestScore <= 0) {
            return {};
        }
        totalScore += bestScore;
        result.highlightRanges.insert(result.highlightRanges.end(), bestRanges.begin(), bestRanges.end());
        i = j;
    }

    MergeRanges(result.highlightRanges);
    totalScore += isFolder ? 8 : 0;
    totalScore -= static_cast<int>(std::min<size_t>(nameLower.size(), 60)) / 4;
    result.score = std::max(1, totalScore);
    return result;
}

}  // namespace etab
