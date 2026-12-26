#pragma once
#include <windows.h>
#include <map>
#include <string>
#include <vector>

inline constexpr wchar_t kAppName[] = L"Wispdesk";

struct Config {
    std::wstring picture;
    std::wstring genre;
    std::vector<std::wstring> library;
    std::vector<std::wstring> dock;
    int shuffleMinutes = 0;
    bool menuBar = true;
    bool showDock = true;
    bool dockAutoHide = true;
    bool hideTaskbar = true;
    bool ownKeys = true;
    bool clock = true;
    bool followTime = true;
    int clockStyle = -1;
    bool snapKeys = true;

    void load();
    // Puts the apps pinned to the Windows taskbar in the dock, in the same order, ahead of anything else there.
    void adoptTaskbarPins();
    void save() const;
    // Writes only the current picture, which is far quicker than writing everything.
    static void savePicture(const std::wstring& picture);
    static void saveDock(const std::vector<std::wstring>& items);
};

std::wstring dataDirectory();
std::vector<std::wstring> taskbarPins();
// How the dock refers to a dropped file or an app from the launcher, so that its open windows are recognised.
std::wstring dockItem(const std::wstring& source);
bool sameItem(const std::wstring& a, const std::wstring& b);
bool startsWithWindows();
bool inRunKey();  // how versions before 2.0.2 started
void setStartsWithWindows(bool enabled);

// Hides the Windows taskbar, or puts it back exactly as it was. Safe to call repeatedly.
void setTaskbarHidden(bool hidden);
// Slides the hidden taskbar into view, for its notification icons.
void peekTaskbar();
inline bool taskbarPeeking = false;

struct Stats {
    int cpu = 0;
    int memory = 0;
    double memoryUsedGb = 0;
    double memoryTotalGb = 0;
    double downBytesPerSecond = 0;
    double upBytesPerSecond = 0;
    int battery = -1;
    bool charging = false;
    bool wired = false;
    DWORD route = 0;  // the connection in use
};

class StatsSampler {
public:
    const Stats& sample();

private:
    Stats current_;
    ULONGLONG idle_ = 0, total_ = 0, received_ = 0, sent_ = 0, tick_ = 0, routeAt_ = 0;
    double down_ = 0, up_ = 0;
    DWORD route_ = 0;
};

std::wstring formatRate(double bytesPerSecond);

struct Screen {
    RECT area{}, work{};
    float scale = 1;
    bool covered = false;     // a maximised window hides the desktop
    bool fullScreen = false;  // the window in front fills all of it, such as a game or video
    bool samePlace(const Screen& other) const { return EqualRect(&area, &other.area) && scale == other.scale; }
};
// Every monitor, the main one first.
std::vector<Screen> screens();
// Fills in what the windows do on each of them.
void readCoverage(std::vector<Screen>& screens);

enum class Snap { Left, Right, Top, Bottom, Fill, Center };
void snapWindow(HWND window, Snap where);
