#pragma once
#include <windows.h>
#include <string>

inline constexpr wchar_t kRuntimeClass[] = L"WispdeskShell";
inline constexpr wchar_t kSettingsClass[] = L"WispdeskPreferences";
inline constexpr UINT kReloadMessage = WM_APP + 2;
inline constexpr UINT kWindowsMessage = WM_APP + 5;  // windows or icons changed
inline constexpr UINT kRadioMessage = WM_APP + 6;    // Wi-Fi or Bluetooth was switched
inline constexpr ULONG_PTR kPictureResult = 0x57697370;  // WM_COPYDATA carrying an error text, empty on success

// Each of these runs in its own short-lived process, so closing one frees all of its memory.
int showSettings(HINSTANCE instance);
int showTasks(HINSTANCE instance);
int showApps(HINSTANCE instance);
void launchSelf(const std::wstring& arguments);
