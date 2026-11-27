#pragma once
// A Bluetooth (BLE) gamepad, e.g. the ShanWan "GamepadSpace-Q36" (turn it on with L + X + Home).
// Runs in its own task: finds the pad, pairs (remembered after the first time), reads its buttons.
#include <Arduino.h>

enum PadButton {
  PAD_UP = 1 << 0, PAD_DOWN = 1 << 1, PAD_LEFT = 1 << 2, PAD_RIGHT = 1 << 3,
  PAD_A = 1 << 4, PAD_B = 1 << 5, PAD_X = 1 << 6, PAD_Y = 1 << 7,
  PAD_L = 1 << 8, PAD_R = 1 << 9, PAD_L2 = 1 << 10, PAD_R2 = 1 << 11,
  PAD_MINUS = 1 << 12, PAD_PLUS = 1 << 13,
};

void padBegin();            // start looking for a pad (in the background)
bool padConnected();
uint16_t padButtons();      // PadButton bits held now
const char* padName();      // the connected pad's name ("" when none)
void padSetEnabled(bool on); // off = drop the pad and stop looking for one
bool padEnabled();
