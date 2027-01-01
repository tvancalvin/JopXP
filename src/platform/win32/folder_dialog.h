// JopXP - Win32 folder picker service for the UI.
#pragma once
#include <windows.h>
#include <string>

bool win32FolderDialog(HWND owner, const std::wstring& title, std::wstring& path);
