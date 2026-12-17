#pragma once

namespace etab {

enum class AppLanguage {
    Auto,
    ZhCn,
    EnUs,
};

void SetAppLanguage(AppLanguage lang) noexcept;
AppLanguage GetAppLanguage() noexcept;
bool IsEnglishUi() noexcept;
const wchar_t* Tr(const wchar_t* zh, const wchar_t* en) noexcept;

}  // namespace etab
