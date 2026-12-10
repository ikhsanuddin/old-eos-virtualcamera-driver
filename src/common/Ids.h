#pragma once
#include <windows.h>

// CLSID of the virtual-camera media source (CanonOldEosCameraSource.dll, registered in HKLM).
inline constexpr wchar_t kSourceClsidString[] = L"{316485B9-EB6B-461C-A377-E4FF2971FB70}";
// Aliases of the same media source. Windows derives the virtual camera's device ID from (name, source CLSID);
// if a client still holds the previous device open, that ID stays blocked until it lets go, so we fall back to an alias.
inline constexpr const wchar_t* kSourceClsidAliases[] = { L"{9EEBC4EB-9BF8-416D-951F-11A6BA8C619F}", L"{89B2AADD-FAC5-4050-BED1-7C3CD1D05CF7}", L"{9096A3BA-6F0A-44D2-989D-A8DE865657DC}" };

inline constexpr wchar_t kAppName[] = L"Canon Old EOS Camera Driver";
inline constexpr wchar_t kAppRegKey[] = L"Software\\Canon Old EOS Camera Driver";
inline constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
inline constexpr wchar_t kAppMutex[] = L"Local\\CanonOldEosCamera.App";
inline constexpr wchar_t kMainWindowClass[] = L"CanonOldEosCamera.Main";
