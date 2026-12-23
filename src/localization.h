#pragma once

#include <windows.h>

enum class EdgeGlowLanguage {
    SimplifiedChinese,
    English
};

inline EdgeGlowLanguage EdgeGlow_GetLanguage()
{
    const LANGID language = GetUserDefaultUILanguage();
    const WORD primary = PRIMARYLANGID(language);
    const WORD sublanguage = SUBLANGID(language);
    if (primary == LANG_CHINESE &&
        (sublanguage == SUBLANG_CHINESE_SIMPLIFIED ||
         sublanguage == SUBLANG_CHINESE_SINGAPORE)) {
        return EdgeGlowLanguage::SimplifiedChinese;
    }
    return EdgeGlowLanguage::English;
}

inline const wchar_t* EdgeGlow_Text(const wchar_t* chinese,
                                     const wchar_t* english)
{
    return EdgeGlow_GetLanguage() == EdgeGlowLanguage::SimplifiedChinese
               ? chinese
               : english;
}
