#include "app/I18n.h"

#include <windows.h>

#include <atomic>

namespace etab {
namespace {

std::atomic<AppLanguage> g_language{AppLanguage::Auto};

}  // namespace

void SetAppLanguage(AppLanguage lang) noexcept {
    g_language.store(lang, std::memory_order_relaxed);
}

AppLanguage GetAppLanguage() noexcept {
    return g_language.load(std::memory_order_relaxed);
}

bool IsEnglishUi() noexcept {
    const AppLanguage lang = GetAppLanguage();
    if (lang == AppLanguage::EnUs) {
        return true;
    }
    if (lang == AppLanguage::ZhCn) {
        return false;
    }
    return PRIMARYLANGID(GetUserDefaultUILanguage()) != LANG_CHINESE;
}

const wchar_t* Tr(const wchar_t* zh, const wchar_t* en) noexcept {
    return IsEnglishUi() ? en : zh;
}

}  // namespace etab
