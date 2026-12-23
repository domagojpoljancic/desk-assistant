#pragma once
// Turns the screen off (backlight off, board keeps running):
//   - at night, between the saved hours (config.h, or POST /night)
//   - when the Mac's display has been off or gone for a while (config.h)
//   - with the power button (button.h), until it is pressed again or the screen is tapped
// A tap lights it for 5 minutes, and a Teams call always lights it.
#include "clock.h"
#include <lvgl.h>
#include <Wire.h>
#include <Preferences.h>
#include <time.h>
#include "displaychip.h"
#include "events.h"
#include "settings.h"
#include "splash.h"

namespace dark {

const uint32_t MAC_AWAY_MS = config::MAC_AWAY_MINUTES * 60000UL;   // 0: never
uint32_t wakeMs = 5UL * 60 * 1000;       // how long a tap keeps it lit

int nightFrom = 0, nightTo = 0;          // minutes after midnight; equal = no night hours
int level = 100;                         // brightness in % when lit (POST /light)
lv_obj_t *root;
bool on = false;                         // is the screen dark right now?
bool lightOk = false;                    // did the backlight accept the last command? (false at startup, so tick() always sets it once)
uint32_t macSeenMs = 0;                  // counts from startup, so a reboot gives the full time too
bool macAway = false, woken = false;
bool everLit = false;                    // has the light been on since the start?
bool byHand = false;                     // switched off with the button
bool shut = false;                       // the device is about to turn off: stay dark
uint32_t touchedMs = 0;
const char *reason = "";

void macSeen() { macSeenMs = millis(); macAway = false; }
void touched() { touchedMs = millis(); woken = true; byHand = false; }
void toggle() {
  if (on) touched();
  else { byHand = true; woken = false; }
}

bool isNight() {
  struct tm t;
  if (nightFrom == nightTo || !localNow(&t)) return false;   // time not known yet
  int now = t.tm_hour * 60 + t.tm_min;
  return nightFrom < nightTo ? now >= nightFrom && now < nightTo : now >= nightFrom || now < nightTo;
}

int parseTime(const String &s) {   // "hh:mm" -> minutes, -1 if invalid
  int h, m;
  char extra;
  if (sscanf(s.c_str(), "%d:%d%c", &h, &m, &extra) != 2 || h < 0 || h > 23 || m < 0 || m > 59) return -1;
  return h * 60 + m;
}

bool setNight(int from, int to) {
  if (from < 0 || to < 0) return false;
  nightFrom = from; nightTo = to;
  Preferences p;
  if (!p.begin("dark", false)) return false;
  bool ok = p.putInt("from", from) && p.putInt("to", to);
  p.end();
  return ok;
}

bool setLevel(int v) {
  if (v < 5 || v > 100) return false;
  level = v;
  lightOk = false;   // tick() sends it
  Preferences p;
  if (!p.begin("dark", false)) return false;
  bool ok = p.putInt("bright", v);
  p.end();
  return ok;
}

String nightText() {
  if (nightFrom == nightTo) return "off";
  char b[16];
  snprintf(b, sizeof b, "%02d:%02d-%02d:%02d", nightFrom / 60, nightFrom % 60, nightTo / 60, nightTo % 60);
  return b;
}

void apply(bool d) {
  bool change = d != on || !everLit;
  if (d && change && everLit && !shut) {
    if (byHand) splash::sleep(level); else splash::fade(level, 0, 500);
  }
  on = d;
  if (d) { lv_obj_clear_flag(root, LV_OBJ_FLAG_HIDDEN); lv_obj_move_foreground(root); }
  else lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
  if (d) splash::hide();
  else if (change && everLit) lv_refr_now(NULL);     // the picture first, then the light
  lightOk = !d && change && everLit ? splash::fade(0, level, 300) : displaychip::light(d ? 0 : level);
  if (!d) everLit = true;
  if (d) events::add("screen dark (%s)", reason); else events::add("screen lit");
  if (!lightOk) events::add("backlight command FAILED");
}

void build() {
  nightFrom = max(0, parseTime(config::NIGHT_FROM));
  nightTo = max(0, parseTime(config::NIGHT_TO));
  Preferences p;
  if (p.begin("dark", true)) { nightFrom = p.getInt("from", nightFrom); nightTo = p.getInt("to", nightTo); level = p.getInt("bright", level); p.end(); }
  root = lv_obj_create(lv_layer_top());   // black cover: the waking tap must not press anything below
  lv_obj_remove_style_all(root);
  lv_obj_set_size(root, 480, 480);
  lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(root, lv_color_hex(0x000000), 0);
  lv_obj_clear_flag(root, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(root, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(root, [](lv_event_t *) { touched(); }, LV_EVENT_RELEASED, NULL);
  lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
}

void tick(bool inCall) {
  static uint32_t last = 0;
  if (millis() - last < 100) return;
  last = millis();
  if (MAC_AWAY_MS && millis() - macSeenMs > MAC_AWAY_MS) macAway = true;
  if (woken && millis() - touchedMs > wakeMs) woken = false;
  if (inCall) byHand = false;              // a call lights the screen; it stays lit afterwards
  bool night = isNight();
  reason = byHand || shut ? "button" : night ? "night" : macAway ? "mac off" : "";
  bool want = shut || ((night || macAway || byHand) && !woken && !inCall);
  if (want != on || !lightOk) apply(want);
}

}  // namespace dark
