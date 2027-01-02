// JopXP - localization loader and formatting checks
#include "core/i18n.h"
#include "core/util.h"
#include <cstdio>
#include <string>

static int failures = 0;

static void check(bool ok, const char* what, int line) {
    if (!ok) {
        std::printf("FAIL: %s (line %d)\n", what, line);
        ++failures;
    }
}

#define CHECK(cond, what) check((cond), (what), __LINE__)

static bool contains(const std::wstring& s, const wchar_t* needle) {
    return s.find(needle) != std::wstring::npos;
}

static bool writeText(const std::wstring& path, const std::wstring& text) {
    return util::writeFile(path, util::narrow(text));
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) {
        std::printf("usage: test_i18n_win <data-dir>\n");
        return 2;
    }
    std::wstring dir = argv[1];
    util::ensureDir(dir);
    util::setLogPath(util::joinPath(dir, L"i18n-test.log"));

    std::wstring langDir = util::joinPath(dir, L"lang");
    util::ensureDir(langDir);

    // English file with a UTF-8 BOM, comments, escapes and a key containing '='.
    std::string enBytes = "\xEF\xBB\xBF";
    enBytes += util::narrow(
        L"# English\n"
        L"Hello=Hello\n"
        L"Count %d=Count %d\n"
        L"Multi\\nLine=Multi\\nLine\n"
        L"Eq\\=Key=Eq\\=Key\n"
        L"Tab\\tKey=Tab\\tKey\n"
        L"%d min ago=%d min ago\n"
        L"Jan=Jan\n");
    CHECK(util::writeFile(util::joinPath(langDir, L"en.ini"), enBytes), "write en.ini");
    CHECK(writeText(util::joinPath(langDir, L"es.ini"),
        L"Hello=Hola\n"
        L"Count %d=Cuenta %d\n"
        L"Multi\\nLine=Línea\\nMúltiple\n"
        L"Eq\\=Key=Clave\\=Igual\n"
        L"Tab\\tKey=Tab\\tClave\n"
        L"%d min ago=hace %d min\n"
        L"Jan=ene\n"), "write es.ini");
    CHECK(writeText(util::joinPath(langDir, L"fr.ini"),
        L"Hello=Bonjour\n"
        L"%d min ago=il y a %d min\n"
        L"Jan=janv.\n"), "write fr.ini");

    // No file loaded: keys pass through untranslated and trf still formats.
    CHECK(i18n::current() == L"en", "initial language is English");
    CHECK(i18n::tr(L"Hello") == L"Hello", "missing table returns the key");
    CHECK(i18n::trf(L"Count %d", 5) == L"Count 5", "missing table formats the key");

    // Language table and code normalization.
    const auto& langs = i18n::languages();
    CHECK(langs.size() == 3, "three supported languages");
    CHECK(langs.size() == 3 && std::wstring(langs[0].code) == L"en" &&
          std::wstring(langs[1].code) == L"es" && std::wstring(langs[2].code) == L"fr",
          "language codes");
    CHECK(langs.size() == 3 && std::wstring(langs[1].name) == L"Espa\u00f1ol" &&
          std::wstring(langs[2].name) == L"Fran\u00e7ais", "native language names");
    CHECK(i18n::normalizeLanguage(L"es-MX") == L"es", "normalize es-MX to es");
    CHECK(i18n::normalizeLanguage(L"FR_fr") == L"fr", "normalize FR_fr to fr");
    CHECK(i18n::normalizeLanguage(L"de") == L"en", "unsupported code becomes en");

    // Spanish.
    std::wstring err;
    CHECK(i18n::loadLanguage(langDir, L"es-MX", &err), "load Spanish");
    CHECK(i18n::current() == L"es", "current language is es");
    CHECK(i18n::tr(L"Hello") == L"Hola", "Spanish translation");
    CHECK(i18n::tr(L"Missing key") == L"Missing key", "missing key falls back to English");
    CHECK(i18n::trf(L"Count %d", 7) == L"Cuenta 7", "trf formats a Spanish format string");
    CHECK(i18n::tr(L"Multi\nLine") == L"Línea\nMúltiple", "\\n escape in key and value");
    CHECK(i18n::tr(L"Eq=Key") == L"Clave=Igual", "\\= escape in key and value");
    CHECK(i18n::tr(L"Tab\tKey") == L"Tab\tClave", "\\t escape in key and value");
    CHECK(contains(util::relativeTime(util::nowMs() - 3 * 60000), L"hace 3 min"), "relativeTime uses Spanish table");
    CHECK(contains(util::formatDateTime(util::parseIsoTime(L"2024-01-15T12:00:00Z"), false, true), L"ene"),
          "month name uses Spanish table");
    std::wstring date = util::formatDateTime(util::parseIsoTime(L"2024-01-15T12:00:00Z"), false, true);
    CHECK(!date.empty() && date[0] >= L'0' && date[0] <= L'9', "Spanish date starts with the day");
    date = util::formatDateTime(util::parseIsoTime(L"2024-01-15T12:00:00Z"), false, false);
    CHECK(!date.empty() && date[0] >= L'0' && date[0] <= L'9', "Spanish date without year starts with the day");

    // English fallback from en.ini, ignoring the BOM and comments.
    CHECK(i18n::loadLanguage(langDir, L"en-US", &err), "load English");
    CHECK(i18n::current() == L"en", "current language is en");
    CHECK(i18n::tr(L"Hello") == L"Hello", "English value from en.ini");
    CHECK(i18n::tr(L"Multi\nLine") == L"Multi\nLine", "English escapes match");

    // French, with missing keys falling back to the English table.
    CHECK(i18n::loadLanguage(langDir, L"fr", &err), "load French");
    CHECK(i18n::current() == L"fr", "current language is fr");
    CHECK(i18n::tr(L"Hello") == L"Bonjour", "French translation");
    CHECK(i18n::tr(L"Count %d") == L"Count %d", "missing French key uses English value");
    CHECK(contains(util::relativeTime(util::nowMs() - 3 * 60000), L"il y a 3 min"), "relativeTime uses French table");
    date = util::formatDateTime(util::parseIsoTime(L"2024-01-15T12:00:00Z"), false, true);
    CHECK(contains(date, L"janv."), "month name uses French table");
    CHECK(!date.empty() && date[0] >= L'0' && date[0] <= L'9', "French date starts with the day");

    // Unsupported code loads English.
    CHECK(i18n::loadLanguage(langDir, L"de", &err), "unsupported code loads English");
    CHECK(i18n::current() == L"en", "unsupported code leaves current en");
    CHECK(i18n::tr(L"Hello") == L"Hello", "unsupported code shows English");

    // Missing translation file keeps English.
    std::wstring partialDir = util::joinPath(dir, L"partial");
    util::ensureDir(partialDir);
    CHECK(writeText(util::joinPath(partialDir, L"en.ini"), L"Hello=Hello\n"), "write partial en.ini");
    CHECK(!i18n::loadLanguage(partialDir, L"es", &err), "missing es.ini reports failure");
    CHECK(!err.empty(), "missing es.ini gives an error message");
    CHECK(i18n::current() == L"en", "missing es.ini keeps current en");
    CHECK(i18n::tr(L"Hello") == L"Hello", "missing es.ini keeps English strings");

    // Missing folder: English and the requested language both fail cleanly.
    std::wstring emptyDir = util::joinPath(dir, L"empty");
    util::ensureDir(emptyDir);
    CHECK(!i18n::loadLanguage(emptyDir, L"en", &err), "missing en.ini reports failure");
    CHECK(i18n::current() == L"en", "missing en.ini keeps current en");
    CHECK(i18n::tr(L"Hello") == L"Hello", "missing folder returns keys");
    CHECK(!i18n::loadLanguage(emptyDir, L"fr", &err), "empty folder reports failure");
    CHECK(i18n::current() == L"en", "empty folder keeps current en");

    // Malformed translation discards partial translations and keeps English.
    std::wstring badDir = util::joinPath(dir, L"bad");
    util::ensureDir(badDir);
    CHECK(writeText(util::joinPath(badDir, L"en.ini"), L"Hello=Hello\nCount %d=Count %d\n"), "write bad en.ini");
    CHECK(writeText(util::joinPath(badDir, L"es.ini"), L"Hello=Hola\nbroken line\n"), "write bad es.ini");
    CHECK(!i18n::loadLanguage(badDir, L"es", &err), "malformed es.ini reports failure");
    CHECK(contains(err, L"missing '='"), "malformed line error names the problem");
    CHECK(i18n::current() == L"en", "malformed es.ini sets current en");
    CHECK(i18n::tr(L"Hello") == L"Hello", "malformed es.ini leaves no partial Spanish");
    CHECK(i18n::tr(L"Count %d") == L"Count %d", "malformed es.ini keeps English fallback");

    // A fixed file loads again after the failure.
    CHECK(writeText(util::joinPath(badDir, L"es.ini"), L"Hello=Hola\n"), "write fixed es.ini");
    CHECK(i18n::loadLanguage(badDir, L"es", &err), "fixed es.ini loads");
    CHECK(i18n::current() == L"es" && i18n::tr(L"Hello") == L"Hola", "fixed es.ini applies");

    if (failures) {
        std::printf("FAILED: %d checks\n", failures);
        return 1;
    }
    std::printf("test_i18n_win: all checks passed\n");
    return 0;
}
