#pragma once
#include "layer.h"
#include "network.h"

// Floating pills along the top of the screen, and the control panel that drops down from them.
class MenuBar {
public:
    MenuBar(HINSTANCE instance, const Screen& screen);
    ~MenuBar();
    void refresh(const Stats& stats);
    void redraw() { drawn_.clear(); drawBar(); }
    // Reads the connections again at the next refresh.
    static void forgetConnections() { wifiAt_ = devicesAt_ = 0; }
    void setFullScreen(bool fullScreen);
    void toggleControls();
    // A short on-screen message in the middle of the bar, used for the volume keys.
    void showLevel(wchar_t symbol, int level);

private:
    enum Tile { kWifi, kBluetooth, kDark, kNight, kPicture, kSettings, kTasks, kLock, kTileCount };
    enum Action { kSystem, kSearch, kActivityMonitor, kTray, kControls, kCalendar, kTerminal, kNetwork, kDevices };
    struct Zone { float left, right; Action action; };
    LRESULT handleBar(UINT message, WPARAM w, LPARAM l, bool& handled);
    LRESULT handlePanel(UINT message, WPARAM w, LPARAM l, bool& handled);
    void reserve();
    void drawBar();
    void drawPanel();
    void readStatus();
    std::wstring tileStatus(int tile, bool& on) const;
    void systemMenu();
    void clickTile(int tile);
    void dragSlider(int x);
    Gdiplus::RectF tileArea(int tile) const;

    void switchTile(int tile);

    Layer bar_, panel_, level_;
    Screen screen_;
    RECT area_{}, panelArea_{};
    float scale_ = 1;
    Stats stats_;
    std::wstring drawn_, front_;
    std::vector<Zone> zones_;
    int volumeLevel_ = -1, brightness_ = -1, dragging_ = -1;
    ULONGLONG closedAt_ = 0, statusAt_ = 0, switchedAt_ = 0;
    int switching_ = -1;
    bool switchingOn_ = false;
    HWND frontWindow_ = nullptr;
    bool home_ = true, internet_ = true, night_ = false;
    // The same for the bars on all monitors
    static inline Wifi wifi_;
    static inline Bluetooth bluetooth_;
    static inline ULONGLONG wifiAt_ = 0, devicesAt_ = 0;
    static inline DWORD route_ = 0;
};
