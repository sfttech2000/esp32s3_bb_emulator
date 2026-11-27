#pragma once
// Each runner plays one ROM until the player picks "Exit" in the in-game menu.
// The cores keep global state, so main.cpp restarts the chip after a runner returns.
#include <Arduino.h>

int videoShownFrames();

void runGB(const char *path);
void runNES(const char *path);
void runSMS(const char *path, bool sg1000);

// Frame-skip helper: draw a frame only when the last one kept to real time.
struct FramePacer {
  int64_t frameUs;
  int skip = 0;
  int frames = 0, drawn = 0;
  int64_t emuSum = 0, statsAt = 0;
  int shownAt = 0;
  explicit FramePacer(int fps) : frameUs(1000000 / fps) {}
  bool drawThisFrame() { return skip == 0; }
  // emuUs: time spent emulating (excluding the wait for the audio buffer)
  void done(bool drew, int64_t emuUs) {
    if (skip > 0) skip--;
    else if (drew && emuUs > frameUs + 1500) skip = 1;
    frames++; drawn += drew; emuSum += emuUs;
    int64_t now = esp_timer_get_time();
    if (now - statsAt > 5000000) {          // a line on the serial port every 5 s
      if (statsAt) printf("fps %.1f, drawn %.1f, on screen %.1f, emu %d us/frame\n", frames * 1e6 / (now - statsAt),
                          drawn * 1e6 / (now - statsAt), (videoShownFrames() - shownAt) * 1e6 / (now - statsAt), (int)(emuSum / frames));
      frames = drawn = 0; emuSum = 0; statsAt = now; shownAt = videoShownFrames();
    }
  }
};
