#pragma once
#include "layer.h"

// What the rest of the desktop needs to know about the current picture, so that everything matches it.
struct Look {
    COLORREF tint = RGB(18, 19, 24), accent = RGB(94, 150, 255);
    bool brightClock = true, depth = false;
    int clockStyle = 0;
    Gdiplus::RectF clock;  // as parts of the screen, so that it fits every monitor
};

const Look& currentLook(bool reload = false);
void saveLook(const Look& look, const std::vector<BYTE>& mask);
// One mask per size of monitor, each starting with its width and height.
void addMask(std::vector<BYTE>& masks, int width, int height, const std::vector<BYTE>& mask);
std::vector<BYTE> clockMask(int width, int height);
RECT clockArea(const Look& look, SIZE screen);
// Keeps or brings back the look that belongs to a finished painting.
void storeLook(const std::wstring& painting);
bool recallLook(const std::wstring& painting);

// Picks colours from the picture and a calm place for the clock, unless `area` already says where it goes.
Look analyse(Gdiplus::Bitmap& picture, SIZE screen, const Gdiplus::RectF* area);
