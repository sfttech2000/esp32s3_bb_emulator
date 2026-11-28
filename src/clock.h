#pragma once
// Real time from the internet (Wi-Fi + NTP), so game clocks (Pokemon Gold/Silver/Crystal...)
// keep going while the console is off. The board has no clock battery: the time is fetched
// at every power-on from the saved Wi-Fi network, then Wi-Fi is switched off again.
#include <Arduino.h>
#include <time.h>

void clockBegin();              // power-on: start fetching the time if a network is saved
void clockPoll();               // launcher loop: switch Wi-Fi off once done (or after 20 s)
void clockStop();               // before a game: Wi-Fi off, its memory back
bool clockValid();              // the real time is known
time_t clockNow();              // seconds since 1970 (valid only when clockValid())
String clockText();             // "11:32" (Thai time) or "" when unknown
void clockMenu();               // the Wi-Fi / clock screen of the game list
void clockKeepForRestart();     // just before ESP.restart(): the time survives it
