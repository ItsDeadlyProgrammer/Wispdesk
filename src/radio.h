#pragma once

enum class Radio { Wifi = 1, Bluetooth = 3 };
// Switches Wi-Fi or Bluetooth on or off. Takes a moment, so it runs in a process of its own.
bool switchRadio(Radio kind, bool on);
