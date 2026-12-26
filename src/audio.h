#pragma once

struct Volume { int level = -1; bool muted = false; };
Volume readVolume();
void writeVolume(int level);
void toggleMute();
