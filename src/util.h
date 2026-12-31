// JopXP - small utility helpers (strings, files, time, encoding)
#pragma once

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef WINVER
#define WINVER 0x0501
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0501
#endif

#include <windows.h>
#include <string>
#include <vector>
#include <cstdint>

namespace util {

std::wstring widen(const std::string& s);
std::string narrow(const std::wstring& s);
std::wstring format(const wchar_t* fmt, ...);
std::string formatA(const char* fmt, ...);

std::wstring trim(const std::wstring& s);
std::wstring lower(std::wstring s);
std::wstring upper(std::wstring s);
bool startsWith(const std::wstring& s, const std::wstring& prefix);
bool endsWith(const std::wstring& s, const std::wstring& suffix);
bool contains(const std::wstring& s, const std::wstring& part);
std::wstring replaceAll(std::wstring s, const std::wstring& from, const std::wstring& to);
std::vector<std::wstring> split(const std::wstring& s, wchar_t sep, bool keepEmpty = false);
std::wstring join(const std::vector<std::wstring>& parts, const std::wstring& sep);

int64_t nowMs();
std::wstring isoTime(int64_t ms);
int64_t parseIsoTime(const std::wstring& iso);
std::wstring formatDateTime(int64_t ms, bool withTime = true, bool withYear = true);
std::wstring formatTime(int64_t ms);
std::wstring formatDateShort(int64_t ms);
std::wstring relativeTime(int64_t ms);
std::wstring humanSize(int64_t bytes);
std::wstring timestampForExport();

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

// Files and paths. All paths use backslashes on Windows.
// Secret settings helpers (Windows DPAPI, available on XP and later).
std::wstring protectSecret(const std::wstring& plain);
std::wstring unprotectSecret(const std::wstring& stored);

bool fileExists(const std::wstring& path);
bool dirExists(const std::wstring& path);
bool ensureDir(const std::wstring& path);
bool ensureDirForFile(const std::wstring& filePath);
bool readFile(const std::wstring& path, std::string& out);
bool readFileText(const std::wstring& path, std::wstring& out);
bool writeFile(const std::wstring& path, const std::string& data);
bool writeFileText(const std::wstring& path, const std::wstring& text);
bool appendFileText(const std::wstring& path, const std::wstring& text);
bool copyFile(const std::wstring& from, const std::wstring& to);
bool moveFile(const std::wstring& from, const std::wstring& to);
bool deleteFile(const std::wstring& path);
bool deleteDirRecursive(const std::wstring& path);
std::vector<std::wstring> listDir(const std::wstring& dirPath, bool dirs = false);
std::wstring joinPath(const std::wstring& a, const std::wstring& b);
std::wstring baseName(const std::wstring& path);
std::wstring fileNameNoExt(const std::wstring& path);
std::wstring extName(const std::wstring& path); // without the dot, lower case
std::wstring parentDir(const std::wstring& path);
bool isPathInside(const std::wstring& baseDir, const std::wstring& path);
std::wstring appDataDir(); // ...\Application Data
std::wstring exeDir();
std::wstring mimeForFile(const std::wstring& path);
bool pickFolder(HWND owner, const std::wstring& title, std::wstring& path);

// Simple application log (data-dir\jopxp.log). Set by the app at startup.
void setLogPath(const std::wstring& path);
void logLine(const std::wstring& text);

} // namespace util
