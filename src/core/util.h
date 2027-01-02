// JopXP - portable utility API shared by the core and the UI.
// Functions in the "platform services" section are implemented per OS in
// src/platform/<name>/ and must not depend on UI code.
#pragma once

#include <string>
#include <vector>
#include <cstdarg>
#include <cstdint>

namespace util {

// ---- Portable helpers (src/core/util.cpp) ----------------------------------
std::wstring widen(const std::string& s);
std::string narrow(const std::wstring& s);
std::wstring vformat(const wchar_t* fmt, va_list args);
std::wstring format(const wchar_t* fmt, ...);
std::string formatA(const char* fmt, ...);

std::wstring trim(const std::wstring& s);
std::wstring lower(std::wstring s);
std::wstring upper(std::wstring s);
bool startsWith(const std::wstring& s, const std::wstring& prefix);
bool endsWith(const std::wstring& s, const std::wstring& suffix);
std::vector<std::wstring> split(const std::wstring& s, wchar_t sep, bool keepEmpty = false);

std::wstring humanSize(int64_t bytes);
int parseInt(const std::wstring& s);
int64_t parseInt64(const std::wstring& s);

// String helpers used by Markdown/HTML code.
std::wstring htmlEscape(const std::wstring& s);
std::wstring jsonEscape(const std::wstring& s);
std::string jsonEscapeA(const std::string& s);

// IDs and encoding.
std::wstring uuid32();
std::string hexEncode(const std::string& bytes);
std::string base64Encode(const std::string& bytes);
std::string base64Decode(const std::string& text);
std::wstring urlEncode(const std::wstring& s);
std::wstring urlDecode(const std::wstring& s);

// Path string helpers.
std::wstring joinPath(const std::wstring& a, const std::wstring& b);
std::wstring baseName(const std::wstring& path);
std::wstring fileNameNoExt(const std::wstring& path);
std::wstring extName(const std::wstring& path); // without the dot, lower case
std::wstring parentDir(const std::wstring& path);
std::wstring mimeForFile(const std::wstring& path);

// ---- Platform services (src/platform/<os>/) --------------------------------
struct FileInfo {
    std::wstring name;
    int64_t size = 0;
    int64_t modified = 0;
};

int64_t nowMs();
int64_t monotonicMs();
std::wstring isoTime(int64_t ms);
int64_t parseIsoTime(const std::wstring& iso);
std::wstring formatDateTime(int64_t ms, bool withTime = true, bool withYear = true);
std::wstring relativeTime(int64_t ms);
std::wstring timestampForExport();

std::string randomBytes(size_t n);
std::wstring decodeTextBytes(const std::string& bytes);

std::wstring protectSecret(const std::wstring& plain);
std::wstring unprotectSecret(const std::wstring& stored);

bool fileExists(const std::wstring& path);
bool dirExists(const std::wstring& path);
bool ensureDir(const std::wstring& path);
bool readFile(const std::wstring& path, std::string& out);
bool readFileText(const std::wstring& path, std::wstring& out);
bool writeFile(const std::wstring& path, const std::string& data);
bool writeFileText(const std::wstring& path, const std::wstring& text);
bool copyFile(const std::wstring& from, const std::wstring& to);
bool deleteFile(const std::wstring& path);
bool deleteDirRecursive(const std::wstring& path);
std::vector<std::wstring> listDir(const std::wstring& dirPath, bool dirs = false);
std::vector<FileInfo> listFileInfo(const std::wstring& dirPath);
std::wstring absolutePath(const std::wstring& path);
bool isPathInside(const std::wstring& baseDir, const std::wstring& path);
std::wstring appDataDir();
std::wstring exeDir();

// Simple application log (data-dir/jopxp.log). Set by the app at startup.
void setLogPath(const std::wstring& path);
void logLine(const std::wstring& text);

} // namespace util
