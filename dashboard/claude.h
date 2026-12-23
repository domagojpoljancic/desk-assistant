#pragma once
// Claude page: this month's usage credits against the limit, as Claude Code's
// /usage shows them. The Mac reads /usage every 15 minutes and sends
// POST /claude?used=123.45&limit=500&resets=2027-01-01&today=3.25&since=13:24
// (since is empty when "today" covers the whole day), or ?error=...
#include "clock.h"
#include <lvgl.h>
#include <time.h>
#include "page.h"

namespace claude {

Page *page;
lv_obj_t *lblUsed, *lblOf, *bar, *lblPct, *lblReset, *statVal[3], *statCap[3], *stats, *lblNote, *fcBox, *fcVal, *fcText;
bool failing = false;   // the Mac could not read the numbers; the note takes the forecast's place
float used = -1, limit = 0, today = -1;
char since[8] = "";
int resetY = 0, resetM = 0, resetD = 0;

lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color, const char *txt = "") {
  lv_obj_t *l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  lv_label_set_text(l, txt);
  return l;
}

String money(float v) {   // 1234.56 -> "$1,235"
  long n = lroundf(v);
  String s = String(n % 1000);
  if (n >= 1000) { while (s.length() < 3) s = "0" + s; s = String(n / 1000) + "," + s; }
  return "$" + s;
}

int daysLeft() {   // until the reset date, counting today
  struct tm t;
  if (!resetY || !localNow(&t)) return -1;
  struct tm r = {};
  r.tm_year = resetY - 1900; r.tm_mon = resetM - 1; r.tm_mday = resetD; r.tm_hour = 12;
  struct tm n = t; n.tm_hour = 12; n.tm_min = n.tm_sec = 0;
  long d = lround(difftime(mktime(&r), mktime(&n)) / 86400.0);
  return d < 1 ? 1 : (int)d;
}

// Forecast for the end of the month: the average per day so far, carried on until the reset
void drawForecast() {
  static const char *MON[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
  time_t now = time(nullptr);
  struct tm e = {}, b = {};
  e.tm_year = b.tm_year = resetY - 1900; e.tm_mday = b.tm_mday = resetD; e.tm_isdst = b.tm_isdst = -1;
  e.tm_mon = resetM - 1; b.tm_mon = resetM - 2;
  time_t end = resetY ? mktime(&e) : 0, begin = resetY ? mktime(&b) : 0;
  uint32_t color = theme::TEXT;
  if (now < 1700000000 || now >= end || now - begin < 86400) {   // too early to say
    lv_label_set_text(fcVal, "--");
    lv_label_set_text(fcText, "From the second day on");
  } else {
    float perSec = used / (now - begin), total = perSec * (end - begin);
    lv_label_set_text(fcVal, money(total).c_str());
    if (used >= limit) { color = 0xFF6B5E; lv_label_set_text(fcText, "Limit reached"); }
    else if (total > limit) {
      color = 0xFF6B5E;
      time_t hit = now + (time_t)((limit - used) / perSec);
      struct tm h;
      localtime_r(&hit, &h);
      lv_label_set_text_fmt(fcText, "Limit reached around %s %d", MON[h.tm_mon], h.tm_mday);
    } else {
      color = total > limit * 0.9f ? theme::WARN : theme::GOOD;
      lv_label_set_text_fmt(fcText, "%s below the limit", money(limit - total).c_str());
    }
  }
  lv_obj_set_style_text_color(fcVal, lv_color_hex(color), 0);
}

// What the page shows. A new amount waits until the page has been in view for a moment,
// then the numbers count up to it.
float seenUsed = -1, seenToday = -1, fromUsed = 0, fromToday = 0;
uint32_t viewMs = 0, rollMs = 0;   // in view since; counting since. 0: no
const uint32_t LOOK_MS = 3000, ROLL_MS = 1400;

void put(lv_obj_t *l, const String &t) { if (strcmp(lv_label_get_text(l), t.c_str())) lv_label_set_text(l, t.c_str()); }

void drawAmounts() {
  float pct = seenUsed / limit * 100, left = limit - seenUsed;
  put(lblUsed, money(seenUsed));
  lv_obj_align_to(lblOf, lblUsed, LV_ALIGN_OUT_RIGHT_BOTTOM, 10, -8);
  lv_bar_set_value(bar, constrain((int)lroundf(pct * 10), 0, 1000), LV_ANIM_OFF);
  put(lblPct, String((int)pct) + "% used");   // rounded down, like /usage
  put(statVal[0], money(left > 0 ? left : 0));
  char b[16];
  snprintf(b, sizeof b, "$%d.%02d", (int)seenToday, (int)(seenToday * 100) % 100);
  put(statVal[2], seenToday < 0 ? String("--") : seenToday < 100 ? String(b) : money(seenToday));
}

// Call from loop(). visible: the page is in view and nothing covers it
void animate(bool visible) {
  if (!visible) {
    viewMs = 0;
    if (rollMs) { rollMs = 0; seenUsed = used; seenToday = today; drawAmounts(); }
    return;
  }
  uint32_t now = millis() | 1;
  if (!viewMs) viewMs = now;
  if (!rollMs) {
    if ((seenUsed == used && seenToday == today) || now - viewMs < LOOK_MS) return;
    rollMs = now;
    fromUsed = seenUsed; fromToday = seenToday;
  }
  static uint32_t last = 0;
  if (now - last < 40) return;
  last = now;
  float x = min(1.0f, (now - rollMs) / (float)ROLL_MS);
  bool end = x >= 1;
  x = 1 - (1 - x) * (1 - x) * (1 - x);   // fast first, then settling
  seenUsed = end ? used : fromUsed + (used - fromUsed) * x;
  seenToday = end ? today : fromToday + (today - fromToday) * x;
  if (end) rollMs = 0;
  drawAmounts();
}

void draw() {
  bool have = used >= 0 && limit > 0;
  for (lv_obj_t *o : { lblUsed, lblOf, bar, lblPct, lblReset, stats })
    if (have) lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
  if (have && !failing) lv_obj_clear_flag(fcBox, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(fcBox, LV_OBJ_FLAG_HIDDEN);
  if (!have) return;
  if (!failing) lv_obj_add_flag(lblNote, LV_OBJ_FLAG_HIDDEN);
  drawForecast();
  float pct = used / limit * 100;
  uint32_t color = pct >= 90 ? 0xFF6B5E : pct >= 75 ? theme::WARN : theme::GOOD;
  lv_label_set_text_fmt(lblOf, "of %s", money(limit).c_str());
  drawAmounts();
  lv_obj_set_style_bg_color(bar, lv_color_hex(color), LV_PART_INDICATOR);
  static const char *MON[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
  if (resetM >= 1 && resetM <= 12) lv_label_set_text_fmt(lblReset, "Resets %s %d", MON[resetM - 1], resetD);
  int days = daysLeft();
  if (days > 0) lv_label_set_text_fmt(statVal[1], "%d", days);
  else lv_label_set_text(statVal[1], "--");
  if (since[0]) lv_label_set_text_fmt(statCap[2], "SINCE %s", since);
  else lv_label_set_text(statCap[2], "TODAY");
}

void showNote(const char *msg) {
  lv_label_set_text(lblNote, msg);
  lv_obj_clear_flag(lblNote, LV_OBJ_FLAG_HIDDEN);
}

// From POST /claude
bool update(const String &u, const String &l, const String &resets, const String &todayText, const String &sinceText, long ageS, const String &err) {
  if (err.length()) {                     // keep the last numbers, but say why they're not current
    failing = true;
    lv_obj_add_flag(fcBox, LV_OBJ_FLAG_HIDDEN);
    showNote(err.c_str());
    lv_obj_align(lblNote, LV_ALIGN_TOP_LEFT, 0, used >= 0 ? 256 : 40);
    return true;
  }
  float nu = u.toFloat(), nl = l.toFloat();
  if (nl <= 0 || nu < 0) return false;
  failing = false;
  used = nu; limit = nl;
  today = todayText.length() ? todayText.toFloat() : -1;
  snprintf(since, sizeof since, "%s", sinceText.c_str());
  int y, m, d;
  if (sscanf(resets.c_str(), "%d-%d-%d", &y, &m, &d) == 3) { resetY = y; resetM = m; resetD = d; }
  // Shown at once: the first amount, and a new day or month (nothing to count up to)
  if (seenUsed < 0 || used < seenUsed || today < seenToday || seenToday < 0) { rollMs = 0; seenUsed = used; seenToday = today; }
  page->updatedMs = millis() - (uint32_t)ageS * 1000;   // how long ago the Mac actually read it
  draw();
  return true;
}

void build(Page &p, lv_obj_t *card) {
  page = &p;
  for (lv_obj_t *o : { p.lblTitle, p.lblValue, p.lblText }) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
  lv_label_set_text(p.lblEyebrow, "CLAUDE");

  lblUsed = label(card, &lv_font_montserrat_48, theme::TEXT);
  lv_obj_align(lblUsed, LV_ALIGN_TOP_LEFT, -2, 34);
  lblOf = label(card, &lv_font_montserrat_22, theme::MUTED);

  bar = lv_bar_create(card);
  lv_obj_set_size(bar, 392, 16);
  lv_obj_set_pos(bar, 0, 112);
  lv_bar_set_range(bar, 0, 1000);
  lv_obj_set_style_radius(bar, 8, 0);
  lv_obj_set_style_radius(bar, 8, LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(bar, lv_color_hex(theme::TILE), 0);
  lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
  lv_obj_clear_flag(bar, LV_OBJ_FLAG_CLICKABLE);

  lblPct = label(card, &lv_font_montserrat_20, theme::TEXT);
  lv_obj_set_pos(lblPct, 0, 142);
  lblReset = label(card, &lv_font_montserrat_16, theme::MUTED);
  lv_obj_align(lblReset, LV_ALIGN_TOP_RIGHT, 0, 145);

  stats = lv_obj_create(card);
  lv_obj_remove_style_all(stats);
  lv_obj_set_size(stats, 392, 60);
  lv_obj_set_pos(stats, 0, 176);
  lv_obj_clear_flag(stats, LV_OBJ_FLAG_CLICKABLE);
  const char *caps[] = { "LEFT", "DAYS LEFT", "TODAY" };
  for (int i = 0; i < 3; i++) {
    lv_obj_t *col = lv_obj_create(stats);
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, 124, 60);
    lv_obj_set_pos(col, i * 134, 0);
    lv_obj_set_style_bg_color(col, lv_color_hex(theme::TILE), 0);
    lv_obj_set_style_bg_opa(col, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(col, 14, 0);
    lv_obj_set_style_pad_hor(col, 12, 0);
    lv_obj_set_style_pad_ver(col, 8, 0);
    lv_obj_clear_flag(col, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *cap = statCap[i] = label(col, &lv_font_montserrat_12, theme::FAINT, caps[i]);
    lv_obj_set_style_text_letter_space(cap, 1, 0);
    statVal[i] = label(col, &lv_font_montserrat_22, theme::TEXT, "--");
    lv_obj_align(statVal[i], LV_ALIGN_BOTTOM_LEFT, 0, 0);
  }

  fcBox = lv_obj_create(card);
  lv_obj_remove_style_all(fcBox);
  lv_obj_set_size(fcBox, 392, 60);
  lv_obj_set_pos(fcBox, 0, 246);
  lv_obj_set_style_bg_color(fcBox, lv_color_hex(theme::TILE), 0);
  lv_obj_set_style_bg_opa(fcBox, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(fcBox, 14, 0);
  lv_obj_set_style_pad_hor(fcBox, 12, 0);
  lv_obj_set_style_pad_ver(fcBox, 8, 0);
  lv_obj_clear_flag(fcBox, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_text_letter_space(label(fcBox, &lv_font_montserrat_12, theme::FAINT, "MONTH-END FORECAST"), 1, 0);
  fcVal = label(fcBox, &lv_font_montserrat_22, theme::TEXT, "--");
  lv_obj_align(fcVal, LV_ALIGN_RIGHT_MID, 0, 0);
  fcText = label(fcBox, &lv_font_montserrat_14, theme::MUTED);
  lv_obj_align(fcText, LV_ALIGN_BOTTOM_LEFT, 0, -3);

  lblNote = label(card, &lv_font_montserrat_16, theme::MUTED, "Waiting for your Mac...");
  lv_obj_set_width(lblNote, 392);
  lv_label_set_long_mode(lblNote, LV_LABEL_LONG_WRAP);
  lv_obj_align(lblNote, LV_ALIGN_TOP_LEFT, 0, 40);
  draw();
}

void tick() {   // "days left" and "per day" change at midnight
  static uint32_t last = 0;
  if (millis() - last > 60000) { last = millis(); if (used >= 0) draw(); }
}

}  // namespace claude
