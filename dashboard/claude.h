#pragma once
// Claude page: this month's usage credits against the limit, as Claude Code's
// /usage shows them. The Mac reads /usage every 15 minutes and after each chat, and sends
// POST /claude?used=123.45&limit=500&resets=2027-01-01&today=3.25&since=13:24
// (since is empty when "today" covers the whole day; pop=1 after a longer task: the page comes up), or ?error=...
#include "clock.h"
#include <lvgl.h>
#include <Preferences.h>
#include <time.h>
#include "page.h"

namespace claude {

Page *page;
lv_obj_t *total, *lblOf, *bar, *lblPct, *lblReset, *statVal[3], *statCap[3], *stats, *lblNote, *fcBox, *fcVal, *fcText;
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
void drawForecast(float used) {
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

// What the page shows. It opens with the amounts it showed last time, also after a restart. Once
// it has been in view for a moment, what was spent since then is played:
// "+$3.20" drops in, flies into the total, the digits roll up like a mileage counter, the bar
// grows with a light running along it, and the forecast follows last.
float seenUsed = -1, seenToday = -1, fromUsed = 0, fromToday = 0, toUsed = 0, toToday = 0;
uint32_t viewMs = 0, rollMs = 0;   // in view since; playing since. 0: no
uint32_t popMs = 0;                // a longer task finished then: the page should come up
bool testing = false;
int freezeAt = -1;                 // for tests: stop at this moment
const uint32_t LOOK_MS = 3000;     // in view this long before it plays
const uint32_t FLY_MS = 1000, HIT_MS = 1300, ROLL_MS = 1600, LIGHT_MS = 2100, END_MS = 2900, DONE_MS = 3600;

// The total: one narrow window per digit, with the digit and the next one in it
const int WHOLE = 5, CELLS = WHOLE + 2, SPARKS = 10;
const int W48 = 31, H48 = 54, W26 = 17, H26 = 30, TOTAL_Y = 34;
struct Cell { lv_obj_t *box, *now, *next; int digit = -1, off = -1; } cell[CELLS];   // 0, 1: cents; then units, tens...
lv_obj_t *lblDollar, *lblComma, *lblDot, *chip, *chipText, *chipNote, *spark[SPARKS], *shine, *ring;
int wholeDigits = 0, totalW = 0;

void put(lv_obj_t *l, const String &t) { if (strcmp(lv_label_get_text(l), t.c_str())) lv_label_set_text(l, t.c_str()); }
void show(lv_obj_t *o, bool on) { if (on == !lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return; if (on) lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); }
float part(int t, int from, int ms) { return constrain((t - from) / (float)ms, 0.0f, 1.0f); }
float easeOut(float x) { x = 1 - x; return 1 - x * x * x; }

uint32_t levelColor(float v) {
  float pct = limit > 0 ? v / limit * 100 : 0;
  return pct >= 90 ? 0xFF6B5E : pct >= 75 ? theme::WARN : theme::GOOD;
}

// Turns the wheels to this amount. Each wheel starts to turn when the one after it goes from 9 to 0
void drawTotal(double cents) {
  int n = 1;
  for (long w = (long)(cents / 100); w >= 10 && n < WHOLE; w /= 10) n++;
  if (n != wholeDigits) {
    wholeDigits = n;
    int x = lv_obj_get_width(lblDollar) + 1;
    for (int i = n - 1; i >= 0; i--) {
      lv_obj_set_x(cell[i + 2].box, x);
      x += W48;
      if (i == 3) { lv_obj_set_x(lblComma, x - 1); x += 11; }
    }
    lv_obj_set_x(lblDot, x);
    lv_obj_set_x(cell[1].box, x + 8);
    lv_obj_set_x(cell[0].box, x + 8 + W26);
    totalW = x + 8 + 2 * W26;
    for (int i = 0; i < WHOLE; i++) show(cell[i + 2].box, i < n);
    show(lblComma, n > 3);
    lv_obj_set_x(lblOf, totalW + 10);
  }
  double unit = 1;
  float carry = 0;
  for (int i = 0; i < CELLS; i++, unit *= 10) {
    double v = cents / unit;
    int digit = (int)fmod(floor(v), 10);
    float turn = i ? carry : (float)(v - floor(v));
    carry = digit == 9 ? turn : 0;
    int h = i < 2 ? H26 : H48, off = (int)(turn * h);
    Cell &c = cell[i];
    if (digit != c.digit) {
      c.digit = digit;
      put(c.now, String(digit));
      put(c.next, String((digit + 1) % 10));
    }
    if (off != c.off) { c.off = off; lv_obj_set_y(c.now, -off); lv_obj_set_y(c.next, h - off); }
  }
}

void colorTotal(lv_color_t c) {
  static uint32_t was = 0xFFFFFFFF;
  if (was == c.full) return;
  was = c.full;
  for (int i = 0; i < CELLS; i++) for (lv_obj_t *l : { cell[i].now, cell[i].next }) lv_obj_set_style_text_color(l, c, 0);
  for (lv_obj_t *l : { lblDollar, lblComma, lblDot }) lv_obj_set_style_text_color(l, c, 0);
}

int barEnd() { return constrain((int)(seenUsed / limit * 392), 0, 392); }

void drawAmounts() {
  float left = limit - seenUsed;
  double cents = seenUsed * 100.0;
  if (!rollMs) cents = floor(cents + 0.5);   // the wheels stand still
  drawTotal(cents);
  lv_bar_set_value(bar, constrain((int)lroundf(seenUsed / limit * 1000), 0, 1000), LV_ANIM_OFF);
  put(lblPct, String((int)(seenUsed / limit * 100)) + "% used");   // rounded down, like /usage
  put(statVal[0], money(left > 0 ? left : 0));
  char b[16];
  snprintf(b, sizeof b, "$%d.%02d", (int)seenToday, (int)(seenToday * 100) % 100);
  put(statVal[2], seenToday < 0 ? String("--") : seenToday < 100 ? String(b) : money(seenToday));
}

void hideEffects() {
  for (lv_obj_t *o : spark) show(o, false);
  for (lv_obj_t *o : { chip, shine, ring }) show(o, false);
  lv_obj_set_style_text_opa(lblOf, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(fcBox, lv_color_hex(theme::TILE), 0);
  colorTotal(lv_color_hex(theme::TEXT));
}

// Keeps the shown amount through a restart
void remember() {
  static float saved = -1;
  if (testing || saved == seenUsed) return;
  saved = seenUsed;
  Preferences p;
  if (!p.begin("claude", false)) return;
  p.putFloat("seen", seenUsed);
  p.end();
}

// These amounts are on the page now, without an animation or after it
void settle(float u, float t) {
  rollMs = 0;
  freezeAt = -1;
  seenUsed = u; seenToday = t;
  remember();
  testing = false;
  hideEffects();
  drawAmounts();
  drawForecast(seenUsed);
  lv_obj_set_style_bg_color(bar, lv_color_hex(levelColor(seenUsed)), LV_PART_INDICATOR);
}
void finish() { settle(toUsed, toToday); }

bool waiting() { return seenUsed >= 0 && used - seenUsed >= 0.005f; }   // an amount that was not shown yet

void begin(uint32_t now) {
  rollMs = now;
  fromUsed = seenUsed; fromToday = seenToday;
  toUsed = used; toToday = today;   // an amount that comes in while this plays has its own turn
  char b[20];
  float d = toUsed - fromUsed;
  if (d < 1000) snprintf(b, sizeof b, "+$%.2f", d); else snprintf(b, sizeof b, "+%s", money(d).c_str());
  put(chipText, b);
  lv_color_t c = lv_color_hex(levelColor(used));
  lv_obj_set_style_text_color(chipText, c, 0);
  for (lv_obj_t *o : spark) lv_obj_set_style_bg_color(o, c, 0);
  lv_obj_set_style_border_color(ring, c, 0);
}

// One picture of the animation, t ms after it began
void playAt(int t) {
  // "+$3.20" slides in where "of $500" is, waits, and flies into the total
  int home = min(totalW + 14, 392 - 150);
  float in = part(t, 0, 320), fly = part(t, FLY_MS, HIT_MS - FLY_MS), back = in - 1;
  back = 1 + 2.4f * back * back * back + 1.4f * back * back;   // a little too far, then back
  show(chip, t < (int)HIT_MS);
  if (t < (int)HIT_MS) {
    lv_obj_set_pos(chip, home + (int)(90 * (1 - back)) - (int)((home - totalW / 2 + 30) * fly * fly), TOTAL_Y + 4 - (int)(14 * sinf(fly * PI)));
    lv_obj_set_style_text_opa(chipText, (lv_opa_t)(255 * min(1.0f, in * 2) * (1 - 0.7f * fly * fly)), 0);
    lv_obj_set_style_text_opa(chipNote, (lv_opa_t)(255 * in * (1 - min(1.0f, fly * 3))), 0);
  }
  lv_obj_set_style_text_opa(lblOf, (lv_opa_t)(255 * max(1 - part(t, 0, 160), part(t, HIT_MS, 300))), 0);

  // It hits: sparks fly, the digits light up and start to roll
  float burst = part(t, HIT_MS, 620);
  bool sparks = t >= (int)HIT_MS && burst < 1;
  for (int i = 0; i < SPARKS; i++) {
    show(spark[i], sparks);
    if (!sparks) continue;
    float a = i * 2 * PI / SPARKS + 0.3f, r = easeOut(burst) * (i % 2 ? 1.0f : 0.72f);
    lv_obj_set_pos(spark[i], totalW / 2 - 3 + (int)(cosf(a) * r * (totalW / 2 + 26)), TOTAL_Y + 24 + (int)(sinf(a) * r * 44 + 14 * burst * burst));
    lv_obj_set_style_bg_opa(spark[i], (lv_opa_t)(255 * (1 - burst * burst)), 0);
  }
  float x = easeOut(part(t, HIT_MS, ROLL_MS));
  seenUsed = x >= 1 ? toUsed : fromUsed + (toUsed - fromUsed) * x;
  seenToday = x >= 1 ? toToday : fromToday + (toToday - fromToday) * x;
  drawAmounts();
  colorTotal(t < (int)HIT_MS ? lv_color_hex(theme::TEXT)
                             : lv_color_mix(lv_color_hex(levelColor(used)), lv_color_hex(theme::TEXT), (uint8_t)(255 * (1 - part(t, HIT_MS + 700, 900)))));

  // A light runs along the bar; where it ends, a ring opens
  int end = barEnd();
  float run = part(t, LIGHT_MS, 800);
  bool lit = run > 0 && run < 1 && end > 60;
  show(shine, lit);
  if (lit) {
    lv_obj_set_x(shine, (int)(run * run * (end - 48)));
    lv_obj_set_style_bg_opa(shine, (lv_opa_t)(190 * min(1.0f, min(run, 1 - run) * 5)), 0);
  }
  float open = part(t, LIGHT_MS + 760, 560);
  bool ringOn = open > 0 && open < 1;
  show(ring, ringOn);
  if (ringOn) {
    int d = 16 + (int)(easeOut(open) * 30);
    lv_obj_set_size(ring, d, d);
    lv_obj_set_pos(ring, min(end - 8, 384) - d / 2, 120 - d / 2);
    lv_obj_set_style_border_opa(ring, (lv_opa_t)(255 * (1 - open)), 0);
  }
  // The forecast last
  if (t >= (int)END_MS) {
    static uint32_t drawnFor = 0;
    if (drawnFor != rollMs) { drawnFor = rollMs; drawForecast(seenUsed); }
    lv_obj_set_style_bg_color(fcBox, lv_color_mix(lv_color_hex(0x46566F), lv_color_hex(theme::TILE), (uint8_t)(255 * (1 - part(t, END_MS, DONE_MS - END_MS - 50)))), 0);
  }
}

uint32_t frames = 0, longest = 0, tested = 0;   // how smoothly the last one played (for tests)

// Call from loop(). visible: the page is in view and nothing covers it
void animate(bool visible) {
  if (!visible) {
    viewMs = 0;
    if (rollMs) finish();
    return;
  }
  uint32_t now = millis() | 1;
  if (!viewMs) viewMs = now;
  if (!rollMs) {
    if (!waiting() || now - viewMs < LOOK_MS) return;
    begin(now);
    frames = longest = 0;
  }
  static uint32_t last = 0;
  if (now - last < 30) return;
  if (frames++) longest = max(longest, now - last);
  last = now;
  int t = now - rollMs;
  if (freezeAt >= 0 && t > freezeAt) {
    if (t < freezeAt + 12000) t = freezeAt; else { finish(); return; }
  }
  if (t >= (int)DONE_MS) { finish(); tested = frames; return; }
  playAt(t);
}

// The page should come up: a longer task finished and it cost something. Gives up after a minute
bool wantsUp() {
  if (popMs && (millis() - popMs > 60000 || !waiting())) popMs = 0;
  return popMs;
}
void cameUp() { popMs = 0; }

// POST /test/claude: plays it again as if the last "add" dollars were new
bool test(float add, int at) {
  if (used < 0 || add <= 0 || add > used) return false;
  if (rollMs) finish();
  hideEffects();
  testing = true;
  seenUsed = used - add;
  seenToday = today < 0 ? -1 : max(0.0f, today - add);
  freezeAt = at;
  drawAmounts();
  return true;
}

void draw() {
  bool have = used >= 0 && limit > 0;
  for (lv_obj_t *o : { total, lblOf, bar, lblPct, lblReset, stats })
    if (have) lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
  if (have && !failing) lv_obj_clear_flag(fcBox, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(fcBox, LV_OBJ_FLAG_HIDDEN);
  if (!have) return;
  if (!failing) lv_obj_add_flag(lblNote, LV_OBJ_FLAG_HIDDEN);
  if (!rollMs) drawForecast(seenUsed);   // a new amount: with the animation
  lv_label_set_text_fmt(lblOf, "of %s", money(limit).c_str());
  if (!rollMs) {
    drawAmounts();
    lv_obj_set_style_bg_color(bar, lv_color_hex(levelColor(seenUsed)), LV_PART_INDICATOR);
  }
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
bool update(const String &u, const String &l, const String &resets, const String &todayText, const String &sinceText, long ageS, const String &err, bool pop) {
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
  if (seenUsed < 0) {   // after a restart: go on from what was shown before it
    Preferences p;
    if (p.begin("claude", true)) { seenUsed = p.getFloat("seen", -1); p.end(); }
  }
  if (seenUsed < 0 || used < seenUsed) settle(used, today);   // the very first amount or a new month: nothing to count up from
  else if (!rollMs && (seenToday < 0 || today < seenToday)) seenToday = today < 0 ? -1 : max(0.0f, today - (used - seenUsed));   // a new day, or restarted
  if (pop && waiting()) popMs = millis() | 1;
  page->updatedMs = millis() - (uint32_t)ageS * 1000;   // how long ago the Mac actually read it
  draw();
  return true;
}

void build(Page &p, lv_obj_t *card) {
  page = &p;
  for (lv_obj_t *o : { p.lblTitle, p.lblValue, p.lblText }) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
  lv_label_set_text(p.lblEyebrow, "CLAUDE");

  auto plain = [](lv_obj_t *parent, int w, int h) {
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
  };
  total = plain(card, 392, H48);
  lv_obj_set_pos(total, -2, TOTAL_Y);
  lblDollar = label(total, &lv_font_montserrat_48, theme::TEXT, "$");
  lblComma = label(total, &lv_font_montserrat_48, theme::TEXT, ",");
  lblDot = label(total, &lv_font_montserrat_26, theme::TEXT, ".");
  lv_obj_set_y(lblDot, 5);
  for (int i = 0; i < CELLS; i++) {
    bool small = i < 2;   // the cents, raised next to the dollars
    cell[i].box = plain(total, small ? W26 : W48, small ? H26 : H48);
    lv_obj_set_y(cell[i].box, small ? 5 : 0);
    for (lv_obj_t **l : { &cell[i].now, &cell[i].next }) {
      *l = label(cell[i].box, small ? &lv_font_montserrat_26 : &lv_font_montserrat_48, theme::TEXT);
      lv_obj_set_width(*l, small ? W26 : W48);
      lv_label_set_long_mode(*l, LV_LABEL_LONG_CLIP);
      lv_obj_set_style_text_align(*l, LV_TEXT_ALIGN_CENTER, 0);
    }
  }
  lv_obj_update_layout(total);
  lblOf = label(card, &lv_font_montserrat_22, theme::MUTED);
  lv_obj_set_y(lblOf, TOTAL_Y + 20);

  bar = lv_bar_create(card);
  lv_obj_set_size(bar, 392, 16);
  lv_obj_set_pos(bar, 0, 112);
  lv_bar_set_range(bar, 0, 1000);
  lv_obj_set_style_radius(bar, 8, 0);
  lv_obj_set_style_radius(bar, 8, LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(bar, lv_color_hex(theme::TILE), 0);
  lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
  lv_obj_clear_flag(bar, LV_OBJ_FLAG_CLICKABLE);

  shine = plain(card, 48, 16);
  lv_obj_set_pos(shine, 0, 112);
  lv_obj_set_style_radius(shine, 8, 0);
  lv_obj_set_style_bg_color(shine, lv_color_white(), 0);
  ring = plain(card, 16, 16);
  lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_border_width(ring, 3, 0);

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

  for (lv_obj_t *&o : spark) {
    o = plain(card, 7, 7);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  }
  chip = plain(card, 170, 60);
  chipText = label(chip, &lv_font_montserrat_34, theme::GOOD);
  chipNote = label(chip, &lv_font_montserrat_12, theme::MUTED, "since last shown");
  lv_obj_set_pos(chipNote, 2, 42);
  hideEffects();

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
