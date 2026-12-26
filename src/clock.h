#pragma once
#include "look.h"

// The clock on the desktop. It is part of the picture: same colours, and hidden where something stands in front of it.
class DeskClock {
public:
    DeskClock(HINSTANCE instance, const RECT& screen);
    void refresh(int style, bool force = false);
    // Keeps the clock just above the desktop, wherever that is now.
    void place();

private:
    void draw(int style);
    Layer layer_;
    RECT screen_;
    int drawnMinute_ = -1;
};

void drawClockFace(Gdiplus::Graphics& g, const Gdiplus::RectF& area, int style, const Gdiplus::Color& ink, const Gdiplus::Color& accent, const SYSTEMTIME& time);
