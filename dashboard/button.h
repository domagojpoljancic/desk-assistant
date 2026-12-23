#pragma once
// The board's power button (Key1; on V4 it pulls GPIO16 low, also on USB power):
//   - short press: screen off, or on again (the board keeps running)
//   - held: a ring fills; let go before it is full and nothing happens
//   - held for 3 s: device off = deep sleep, with light, panel and Wi-Fi off. The screen goes
//     black at 3 s; after letting go it saves the news and sleeps. The next press starts it.
#include <WiFi.h>
#include <driver/rtc_io.h>
#include <esp_sleep.h>
#include "dark.h"
#include "news.h"
#include "splash.h"

namespace button {

const gpio_num_t PIN = GPIO_NUM_16;
const uint32_t HOLD_MS = 3000, RING_FROM_MS = 700, STEADY_MS = 30;   // from 700 ms a ring shows how long to hold
bool raw = false, down = false, armed = false, closing = false;
uint32_t rawMs = 0, downMs = 0, closingMs = 0;
uint32_t presses = 0;                 // GET / shows it, to test the wiring
uint32_t simUntil = 0;                // POST /test/button

// A quick click can fall between two passes of loop(), so the pin's interrupt notes it too
volatile uint32_t lowMs = 0;
volatile bool clicked = false;
void IRAM_ATTR onChange() {
  if (digitalRead(PIN) == LOW) lowMs = millis();
  else if (lowMs && millis() - lowMs >= 20) clicked = true;
}

void begin() {
  rtc_gpio_deinit(PIN);               // it was the wake-up pin while asleep
  pinMode(PIN, INPUT_PULLUP);
  attachInterrupt(PIN, onChange, CHANGE);
}

void sleepNow() {
  events::add("off (button held)");
  detachInterrupt(PIN);
  displaychip::light(0);
  displaychip::set(displaychip::REG_OUTPUT, displaychip::OUT_RESET);   // panel and touch held in reset
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  rtc_gpio_pullup_en(PIN);
  rtc_gpio_pulldown_dis(PIN);
  esp_sleep_enable_ext0_wakeup(PIN, 0);
  esp_deep_sleep_start();
}

void tick() {
  if (simUntil && (int32_t)(millis() - simUntil) >= 0) simUntil = 0;
  bool now = digitalRead(PIN) == LOW || simUntil;
  if (now != raw) { raw = now; rawMs = millis(); }
  if (closing) {   // wait for the finger to lift (else it would wake at once) and for the news to be saved
    if (!raw && millis() - rawMs > 200 && (news::closed || millis() - closingMs > 30000)) sleepNow();
    return;
  }
  if (millis() - rawMs < STEADY_MS) return;
  if (!armed) { armed = !raw; clicked = false; return; }   // the press that started the board doesn't count
  if (raw && !down) { down = true; downMs = millis(); presses++; }
  else if (raw && millis() - downMs > HOLD_MS) {
    closing = true;
    closingMs = millis();
    if (!dark::on) splash::goodbye(dark::level);   // before saving the news, which would make it stutter
    dark::shut = true;
    news::close();
  }
  else if (raw && !dark::on && millis() - downMs > RING_FROM_MS) splash::holding((float)(millis() - downMs - RING_FROM_MS) / (HOLD_MS - RING_FROM_MS));
  else if (!raw && (down || clicked)) {
    if (!down) presses++;
    bool changedMind = splash::covering();   // let go before the ring was full: nothing happens
    down = clicked = false;
    splash::holding(-1);
    if (!changedMind) dark::toggle();
  }
}

}  // namespace button
