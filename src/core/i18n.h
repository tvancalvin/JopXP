// JopXP - localization string tables
#pragma once

#include <string>
#include <vector>

namespace i18n {

struct LanguageInfo {
    const wchar_t* code;
    const wchar_t* name;
};

// Supported languages: code and native display name.
const std::vector<LanguageInfo>& languages();

// Map a code such as "es-MX" to a supported code. Unknown codes become "en".
std::wstring normalizeLanguage(const std::wstring& code);

// Active language code.
std::wstring current();

// Load <dir>/en.ini, then <dir>/<code>.ini for a supported code.
// Keys are the English UI text. Lines that start with '#' are comments.
// Escapes: \n, \r, \t, \\ and \=.
// On failure, discard partial translations, keep only English when en.ini
// loaded, set the active language to "en" and return false.
bool loadLanguage(const std::wstring& dir, const std::wstring& code, std::wstring* err = nullptr);

// Return the translation for key, or key itself when no translation exists.
std::wstring tr(const wchar_t* key);

// Translate a printf-style format string, then format it with the arguments.
std::wstring trf(const wchar_t* key, ...);

} // namespace i18n
