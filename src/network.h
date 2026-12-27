#pragma once
#include <string>

struct Wifi {
    bool present = false, on = false, connected = false;
    int signal = 0;  // percent
    std::wstring name;
};
// `radio` also finds out whether Wi-Fi is switched on while not connected.
Wifi readWifi(bool radio);
bool internetReachable();

struct Bluetooth {
    bool present = false, on = false;
    int devices = 0;
    std::wstring device;  // one of the connected devices
};
Bluetooth readBluetooth();
