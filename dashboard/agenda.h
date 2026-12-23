#pragma once
// Calendar page: today's meetings. The current or next one large with a countdown
// ring, the rest of the day as a timeline below. The Mac sends the events:
//   POST /agenda {"date":"2026-12-22","age":0,"events":[{"s":"09:30","e":"10:00","t":"Daily","o":0}]}
// "o":1 = you have not accepted it: only listed (greyed, hollow marker), never counted down to.
//   (or {"error":"..."}). The countdown runs here, so it stays exact between updates.
#include "clock.h"
#include <lvgl.h>
#include <ArduinoJson.h>
#include <time.h>
#include <algorithm>
#include "page.h"
#include "news.h"   // news::clean() turns titles into characters the fonts have

namespace agenda {

const int MAX_EVENTS = 24, ROWS = 4;
const uint32_t CAL_VIOLET = 0xA78BFA, CAL_AMBER = 0xF2B84B, CAL_GREEN = 0x5EE6B0;
struct Event { int start, end; String title; bool open; };   // minutes after midnight; open: not accepted yet

Page *page;
Event events[MAX_EVENTS];
int count = 0, announced = -1;       // announced: day of the month * 1440 + start of the last one
char date[11] = "";
String problem;

lv_obj_t *freeBox, *hero, *chip, *title, *when, *ring, *ringBig, *ringSmall;
lv_obj_t *rows, *rowTime[ROWS], *rowBar[ROWS], *rowTitle[ROWS];
lv_obj_t *empty, *emptyIcon, *emptyDisc, *emptyTitle, *emptySub;

lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color, const char *txt = "") {
  lv_obj_t *l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  lv_label_set_text(l, txt);
  return l;
}

lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, int radius = 0) {
  lv_obj_t *b = lv_obj_create(parent);
  lv_obj_remove_style_all(b);
  lv_obj_set_pos(b, x, y);
  lv_obj_set_size(b, w, h);
  lv_obj_set_style_radius(b, radius, 0);
  lv_obj_clear_flag(b, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
  return b;
}

void setText(lv_obj_t *l, const String &t) {   // only redraw what changed
  if (strcmp(lv_label_get_text(l), t.c_str())) lv_label_set_text(l, t.c_str());
}

void show(lv_obj_t *o, bool on) {
  if (on == !lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;   // setting it again would redraw it
  if (on) lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

String clockText(int m) {
  char b[6];
  snprintf(b, sizeof b, "%02d:%02d", (m / 60) % 24, m % 60);
  return b;
}

String span(int m) {   // 12 -> "12m", 60 -> "1h", 80 -> "1h20"
  if (m < 60) return String(m) + "m";
  char b[8];
  if (m % 60) snprintf(b, sizeof b, "%dh%02d", m / 60, m % 60); else snprintf(b, sizeof b, "%dh", m / 60);
  return b;
}

bool nowMinutes(int &m, char *today) {
  struct tm t;
  if (!localNow(&t)) return false;
  m = t.tm_hour * 60 + t.tm_min;
  strftime(today, 11, "%Y-%m-%d", &t);
  return true;
}

void message(const char *icon, const char *head, const String &sub, uint32_t color) {
  show(hero, false);
  show(freeBox, false);
  show(rows, false);
  show(empty, true);
  setText(emptyIcon, icon);
  setText(emptyTitle, head);
  setText(emptySub, sub);
  lv_obj_set_style_text_color(emptyIcon, lv_color_hex(color), 0);
  lv_obj_set_style_border_color(emptyDisc, lv_color_hex(color), 0);
}

int lastMinute = -1;               // start of the meeting whose last minute is running, or -1

int secondsTo(int start) {
  struct tm t;
  if (!localNow(&t)) return 0;
  return start * 60 - (t.tm_hour * 3600 + t.tm_min * 60 + t.tm_sec);
}

void ringWidth(int w) { for (int part : { (int)LV_PART_MAIN, (int)LV_PART_INDICATOR }) lv_obj_set_style_arc_width(ring, w, part); }

void draw() {
  int now;
  char today[11];
  if (!nowMinutes(now, today) || strcmp(today, date)) {
    message(LV_SYMBOL_REFRESH, "Calendar", problem.length() ? problem : String("Waiting for your Mac..."), theme::MUTED);
    return;
  }
  // The meeting in front: the shortest one running now, until it ends; otherwise the next one.
  // While one is running, the next counts down in the list below.
  // Only accepted ones: you are not "in" the others, and nothing counts down to them.
  int current = -1, next = -1, waiting = 0;
  for (int i = 0; i < count; i++) {
    const Event &e = events[i];
    if (e.open) { waiting += e.end > now; continue; }
    if (e.start <= now && now < e.end) {
      if (current < 0 || e.end - e.start < events[current].end - events[current].start) current = i;
    } else if (e.start > now && (next < 0 || e.start < events[next].start)) next = i;
  }
  int front = current >= 0 ? current : next;
  if (front < 0 && !waiting) {
    message(LV_SYMBOL_OK, count ? "All done for today" : "No meetings today", "Enjoy the quiet.", CAL_GREEN);
    return;
  }
  show(empty, false);
  show(hero, front >= 0);
  show(freeBox, front < 0);   // only meetings you haven't accepted are left
  show(rows, true);

  if (front >= 0) {
    const Event &f = events[front];
    bool running = f.start <= now;
    int togo = f.start - now, left = f.end - now;
    uint32_t accent = running ? CAL_GREEN : togo <= 5 ? CAL_AMBER : CAL_VIOLET;
    uint32_t bg = running ? 0x14322C : togo <= 5 ? 0x3A2C15 : 0x292447;
    lv_obj_set_style_bg_color(hero, lv_color_hex(bg), 0);
    String state = running ? String("NOW") : togo < 60 ? "IN " + String(togo) + " MIN" : "NEXT  \xE2\x80\xA2  IN " + span(togo);
    setText(chip, state);
    lv_obj_set_style_text_color(chip, lv_color_hex(accent), 0);
    setText(title, f.title);
    setText(when, clockText(f.start) + " - " + clockText(f.end));
    // Ring: fills up while you wait (last hour), then shows how far the meeting is
    int fill = running ? (now - f.start) * 1000 / max(1, f.end - f.start) : (60 - min(togo, 60)) * 1000 / 60;
    lv_arc_set_value(ring, constrain(fill, 0, 1000));
    lv_obj_set_style_arc_color(ring, lv_color_hex(accent), LV_PART_INDICATOR);
    bool counting = !running && togo <= 1 && secondsTo(f.start) <= 60;   // the last minute, in seconds
    if (!counting && lastMinute >= 0) ringWidth(8);
    lastMinute = counting ? f.start : -1;
    setText(ringBig, counting ? String(max(0, secondsTo(f.start))) + "s" : running ? span(left) : togo < 60 ? span(togo) : clockText(f.start));
    setText(ringSmall, running ? "left" : togo < 60 ? "to go" : "start");
  }

  // Timeline: everything else that isn't over yet, in time order
  int order[MAX_EVENTS], n = 0;
  for (int i = 0; i < count; i++) if (i != front && events[i].end > now) order[n++] = i;   // events are sorted
  for (int k = 0; k < ROWS; k++) {
    bool more = k == ROWS - 1 && n > ROWS;
    bool used = k < n;
    lv_obj_t *row = lv_obj_get_parent(rowTime[k]);
    show(row, used);
    if (!used) continue;
    const Event &e = events[order[k]];
    bool on = e.start <= now && !e.open;
    int togo = e.start - now;
    bool soon = !more && !e.open && togo > 0 && togo <= 10;
    setText(rowTime[k], more ? String("") : on ? String("now") : soon ? "in " + String(togo) + "m" : clockText(e.start));
    lv_obj_set_style_text_color(rowTime[k], lv_color_hex(on ? CAL_GREEN : soon ? CAL_AMBER : theme::MUTED), 0);
    show(rowBar[k], !more);
    uint32_t mark = on ? CAL_GREEN : soon ? CAL_AMBER : CAL_VIOLET;
    bool hollow = !more && e.open;
    lv_obj_set_style_bg_color(rowBar[k], lv_color_hex(mark), 0);
    lv_obj_set_style_bg_opa(rowBar[k], hollow ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(rowBar[k], hollow ? 2 : 0, 0);
    lv_obj_set_style_border_color(rowBar[k], lv_color_hex(mark), 0);
    setText(rowTitle[k], more ? "+" + String(n - ROWS + 1) + " more later" : e.title);
    lv_obj_set_style_text_color(rowTitle[k], lv_color_hex(more || e.open ? theme::MUTED : theme::TEXT), 0);
  }
}

// From POST /agenda
bool update(const String &body) {
  JsonDocument doc;
  if (deserializeJson(doc, body) != DeserializationError::Ok) return false;
  if (doc["error"].is<const char *>()) {
    problem = doc["error"].as<const char *>();
    draw();
    return true;
  }
  JsonArray list = doc["events"];
  const char *d = doc["date"] | "";
  if (strlen(d) != 10 || list.isNull()) return false;
  strcpy(date, d);
  problem = "";
  count = 0;
  for (JsonObject o : list) {
    int sh, sm, eh, em;
    if (count >= MAX_EVENTS || sscanf(o["s"] | "", "%d:%d", &sh, &sm) != 2 || sscanf(o["e"] | "", "%d:%d", &eh, &em) != 2) continue;
    Event &e = events[count];
    e.start = sh * 60 + sm;
    e.end = max(eh * 60 + em, e.start + 1);
    e.title = news::clean(String(o["t"] | ""));
    e.open = (o["o"] | 0) != 0;
    if (!e.title.length()) e.title = "(no title)";
    count++;
  }
  std::stable_sort(events, events + count, [](const Event &a, const Event &b) { return a.start < b.start; });
  page->updatedMs = millis() - (uint32_t)(doc["age"] | 0) * 1000;
  draw();
  return true;
}

// Your own blocks are not calls
bool isBlock(const String &title) {
  String t = title;
  t.toLowerCase();
  for (const char *w : { "focus", "lunch", "break", "blocker", "mittag", "ooo" })
    if (t == w || t.startsWith(String(w) + " ")) return true;
  return false;
}

// The next meeting after the call you're in. One that starts within 5 minutes after
// your call began is that call (you joined early), so it is skipped.
// Meetings you haven't accepted don't count. Returns false if there is no calendar data for today.
bool nextCall(long callSeconds, String &titleOut, int &start, int &togo) {
  int now;
  char today[11];
  if (!nowMinutes(now, today) || strcmp(today, date)) return false;
  int began = now - (int)(callSeconds / 60);
  titleOut = "";
  for (int i = 0; i < count; i++) {   // events are sorted by start
    const Event &e = events[i];
    if (e.start <= now || e.start <= began + 5 || e.open || isBlock(e.title)) continue;
    titleOut = e.title;
    start = e.start;
    togo = e.start - now;
    break;
  }
  return true;
}

// Called while the page is in view: in the last minute before a meeting the ring pulses
void animate() {
  static uint32_t last = 0;
  if (lastMinute < 0 || millis() - last < 60) return;
  last = millis();
  int left = secondsTo(lastMinute);
  if (left <= 0) { draw(); return; }   // it starts
  setText(ringBig, String(left) + "s");
  static int was = 0;
  int w = lroundf(9.5f + 2.5f * sinf(millis() % 1000 / 1000.0f * 2 * M_PI));
  if (w != was) ringWidth(was = w);
}

// True once, when a meeting is about to start (5 minutes ahead)
bool dueSoon() {
  int now;
  char today[11];
  if (!nowMinutes(now, today) || strcmp(today, date)) return false;
  for (int i = 0; i < count; i++) {
    int togo = events[i].start - now, id = atoi(today + 8) * 1440 + events[i].start;
    if (!events[i].open && togo > 0 && togo <= 5 && id != announced) {
      announced = id;
      draw();
      return true;
    }
  }
  return false;
}

void build(Page &p, lv_obj_t *card) {
  page = &p;
  for (lv_obj_t *o : { p.lblTitle, p.lblValue, p.lblText }) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);

  hero = box(card, 0, 28, 392, 124, 22);
  lv_obj_set_style_bg_opa(hero, LV_OPA_COVER, 0);
  chip = label(hero, &lv_font_montserrat_14, CAL_VIOLET);
  lv_obj_set_style_text_letter_space(chip, 2, 0);
  lv_obj_set_pos(chip, 18, 14);
  title = label(hero, &lv_font_montserrat_22, theme::TEXT);
  lv_obj_set_pos(title, 18, 36);
  lv_obj_set_size(title, 260, 52);                 // two lines
  lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
  when = label(hero, &lv_font_montserrat_16, 0xB9C0CE);
  lv_obj_set_pos(when, 18, 96);

  // Nothing accepted left: plain text without a card, so it can't be taken for a meeting
  freeBox = box(card, 0, 28, 392, 130);
  lv_obj_t *ok = label(freeBox, &lv_font_montserrat_26, CAL_GREEN, LV_SYMBOL_OK);
  lv_obj_align(ok, LV_ALIGN_TOP_MID, 0, 12);
  lv_obj_t *none = label(freeBox, &lv_font_montserrat_18, theme::MUTED, "No accepted meetings left today");
  lv_obj_align(none, LV_ALIGN_TOP_MID, 0, 50);
  lv_obj_t *cap = label(freeBox, &lv_font_montserrat_12, theme::FAINT, "NOT ACCEPTED");
  lv_obj_set_style_text_letter_space(cap, 1, 0);
  lv_obj_set_pos(cap, 6, 112);

  ring = lv_arc_create(hero);
  lv_obj_remove_style_all(ring);
  lv_obj_set_size(ring, 90, 90);
  lv_obj_set_pos(ring, 286, 17);
  lv_arc_set_rotation(ring, 270);
  lv_arc_set_bg_angles(ring, 0, 360);
  lv_arc_set_range(ring, 0, 1000);
  for (lv_style_selector_t part : { (lv_style_selector_t)LV_PART_MAIN, (lv_style_selector_t)LV_PART_INDICATOR }) {
    lv_obj_set_style_arc_width(ring, 8, part);
    lv_obj_set_style_arc_rounded(ring, true, part);
  }
  lv_obj_set_style_arc_color(ring, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
  lv_obj_set_style_arc_opa(ring, LV_OPA_10, LV_PART_MAIN);
  lv_obj_clear_flag(ring, LV_OBJ_FLAG_CLICKABLE);
  ringBig = label(ring, &lv_font_montserrat_20, theme::TEXT);
  lv_obj_align(ringBig, LV_ALIGN_CENTER, 0, -7);
  ringSmall = label(ring, &lv_font_montserrat_12, 0xB9C0CE);
  lv_obj_align(ringSmall, LV_ALIGN_CENTER, 0, 15);

  rows = box(card, 0, 164, 392, 138);
  for (int k = 0; k < ROWS; k++) {
    lv_obj_t *row = box(rows, 0, k * 34, 392, 32);
    rowTime[k] = label(row, &lv_font_montserrat_16, theme::MUTED);
    lv_obj_set_pos(rowTime[k], 6, 7);
    rowBar[k] = box(row, 62, 6, 8, 20, 3);
    lv_obj_set_style_bg_opa(rowBar[k], LV_OPA_COVER, 0);
    rowTitle[k] = label(row, &lv_font_montserrat_18, theme::TEXT);
    lv_obj_set_pos(rowTitle[k], 80, 6);
    lv_obj_set_size(rowTitle[k], 308, 22);         // one line
    lv_label_set_long_mode(rowTitle[k], LV_LABEL_LONG_DOT);
  }

  empty = box(card, 0, 40, 392, 250);
  emptyDisc = box(empty, 148, 16, 96, 96, LV_RADIUS_CIRCLE);
  lv_obj_set_style_border_width(emptyDisc, 5, 0);
  emptyIcon = label(emptyDisc, &lv_font_montserrat_34, CAL_GREEN);
  lv_obj_center(emptyIcon);
  emptyTitle = label(empty, &lv_font_montserrat_26, theme::TEXT);
  lv_obj_align(emptyTitle, LV_ALIGN_TOP_MID, 0, 134);
  emptySub = label(empty, &lv_font_montserrat_16, theme::MUTED);
  lv_obj_set_width(emptySub, 380);
  lv_obj_set_style_text_align(emptySub, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_long_mode(emptySub, LV_LABEL_LONG_WRAP);
  lv_obj_align(emptySub, LV_ALIGN_TOP_MID, 0, 172);
  draw();
}

void tick() {
  static uint32_t last = 0;
  if (millis() - last > 2000) { last = millis(); draw(); }
}

}  // namespace agenda
