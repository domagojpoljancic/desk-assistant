#pragma once
// The small chip that powers the panel, resets it, dims its light and drives the buzzer.
// It confirms every command but needs a pause before the next one: sent back to back, as
// Waveshare's library does, "panel on" got lost in 38 of 40 tries (black screen), or
// landed in the wrong register (beep). With 2 ms or more, 0 of 40. So: pause 5 ms, read
// back, repeat if it didn't arrive.
#include "WS_CH32_IO.h"

namespace displaychip {

using namespace WS_CH32_IO;
const int PAUSE_MS = 5;

inline int get(uint8_t reg) {   // -1: no answer
  delay(PAUSE_MS);
  uint8_t v = 0;
  bool ok = readRegister(Wire, reg, &v, I2C_ADDRESS, 1);
  delay(PAUSE_MS);
  return ok ? v : -1;
}

inline bool set(uint8_t reg, uint8_t value) {
  for (int i = 0; i < 6; i++) {
    delay(PAUSE_MS);
    writeRegister(Wire, reg, value, I2C_ADDRESS, 1);
    if (get(reg) == value) return true;
  }
  return false;
}

// Brightness 0 (off) to 100. The chip's scale runs backwards on this board: 0 is brightest
// and 255 is off, although Waveshare's README says the opposite (seen on the glass, 2026-12-23).
inline bool light(int percent) { return set(REG_PWM, 255 - constrain(percent, 0, 100) * 255 / 100); }
inline int lightPercent() { int v = get(REG_PWM); return v < 0 ? -1 : (255 - v) * 100 / 255; }

// Resets the panel, then powers it. The light stays off until the first picture.
inline bool begin() {
  recoverI2CBus();
  Wire.begin(DEFAULT_I2C_SDA, DEFAULT_I2C_SCL);
  Wire.setClock(DEFAULT_I2C_FREQ);
  delay(20);
  bool ok = light(0) && set(REG_OUTPUT, OUT_RESET) && set(REG_DIRECTION, DIR_DEFAULT);
  delay(200);
  ok = set(REG_OUTPUT, OUT_DISPLAY_ON) && ok;
  delay(200);
  return ok;
}

inline bool powered() { return get(REG_OUTPUT) == OUT_DISPLAY_ON && get(REG_DIRECTION) == DIR_DEFAULT; }

}  // namespace displaychip
