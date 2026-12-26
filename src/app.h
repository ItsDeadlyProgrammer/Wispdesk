#pragma once
#include <windows.h>
#include <map>
#include <string>
#include <vector>

inline constexpr wchar_t kAppName[] = L"Wispdesk";

enum class Fit { Fill, Contain, Stretch };
enum class BatteryMode { Normal, Reduce, Pause };

struct Config {
    std::wstring wallpaper = L"shader:aurora";
    std::map<std::wstring, std::wstring> perMonitor;
    std::vector<std::wstring> library;
    int fps = 30;
    int renderScale = 75;
    int speed = 100;
    int volume = 0;
    int shuffleMinutes = 0;
    Fit fit = Fit::Fill;
    BatteryMode battery = BatteryMode::Reduce;
    bool pauseWhenCovered = true;
    bool clock = true;
    bool stats = true;
    bool taskbarStats = false;

    void load();
    void save() const;
    const std::wstring& forMonitor(const std::wstring& device) const;
};

std::wstring dataDirectory();
bool startsWithWindows();
void setStartsWithWindows(bool enabled);

struct Stats {
    int cpu = 0;
    int memory = 0;
    double memoryUsedGb = 0;
    double memoryTotalGb = 0;
    double downBytesPerSecond = 0;
    double upBytesPerSecond = 0;
    double diskFreeGb = 0;
    int battery = -1;
    bool charging = false;
};

class StatsSampler {
public:
    const Stats& sample();

private:
    Stats current_;
    ULONGLONG idle_ = 0, total_ = 0, received_ = 0, sent_ = 0, tick_ = 0;
};

// Premultiplied BGRA pixels, placed relative to the monitor's top left corner.
struct Overlay {
    std::vector<DWORD> pixels;
    SIZE size{};
    POINT position{};
};

std::wstring formatRate(double bytesPerSecond);

// The Explorer window that wallpapers are parented to, and the window they must sit behind, if any.
struct DesktopHost {
    HWND parent = nullptr;
    HWND icons = nullptr;
};

DesktopHost findDesktopHost();
void attachToDesktop(HWND window, const DesktopHost& host, const RECT& screenRect);
void restoreStaticWallpaper();

struct MonitorInfo {
    std::wstring device;
    RECT rect;
    RECT work;
    UINT dpi;
};

std::vector<MonitorInfo> listMonitors();
std::vector<bool> coveredMonitors(const std::vector<MonitorInfo>& monitors);
