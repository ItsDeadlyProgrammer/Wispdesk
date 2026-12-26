#pragma once
#include <windows.h>

inline constexpr wchar_t kRuntimeClass[] = L"WispdeskRuntime";
inline constexpr UINT kReloadMessage = WM_APP + 2;

// The windows below run in their own short-lived process, so closing them frees all of their memory.
int showSettings(HINSTANCE instance);
int showTasks(HINSTANCE instance);
void launchSelf(const wchar_t* arguments);
