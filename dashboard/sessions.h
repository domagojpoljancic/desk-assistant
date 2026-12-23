#pragma once
// Sessions page: what you left Claude doing. The Mac sends every chat of the last day
// (POST /sessions): its name, state and the result. Finished ones are
// lit up with a check until you come back to that chat on the Mac or press the check; then they
// turn grey. An icon tells regular chats from Claude Code.
#include <lvgl.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <time.h>
#include <vector>
#include <algorithm>
#include "page.h"
#include "chat_icons.h"
#include "news.h"   // news::clean(), news::label(), news::keyOf()

namespace sessions {

const int ROWS = 4, ROW_H = 69;
const uint32_t S_BLUE = 0x7FB2FF;
const uint32_t STALE_MS = 5UL * 60 * 1000;   // no word from the Mac for this long
const size_t MAX_CLEARED = 40;

// st: 0 stopped for permission, 1 finished with a question, 2 working, 3 finished and not seen yet, 4 done
struct Chat { uint64_t key; String name, res; int st; time_t since; bool chat; };

Page *page;
std::vector<Chat> chats;
std::vector<uint64_t> cleared, announced;
bool first = true, popUp = false;
uint32_t heardMs = 0;
uint64_t rowKey[ROWS];
lv_obj_t *row[ROWS], *bar[ROWS], *lblName[ROWS], *lblState[ROWS], *lblRes[ROWS], *btnOk[ROWS], *line[ROWS];
lv_obj_t *lblCount, *emptyBox, *emptyTitle, *emptySub;
lv_obj_t *glow[ROWS], *spin[ROWS], *icon[ROWS];   // tinted rows: running ones with a turning ring, unopened results with a check
lv_obj_t *flash;                  // lights up behind a chat that just finished
uint64_t flashKey = 0;
uint32_t flashSet = 0, flashMs = 0;   // finished then; lit up since. 0: no

bool has(const std::vector<uint64_t> &v, uint64_t k) { return std::find(v.begin(), v.end(), k) != v.end(); }

void setText(lv_obj_t *l, const String &s) { if (strcmp(lv_label_get_text(l), s.c_str())) lv_label_set_text(l, s.c_str()); }
void show(lv_obj_t *o, bool on) { if (on == !lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return; if (on) lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); }

String span(time_t since) {
  long m = max(0L, (long)(time(nullptr) - since) / 60);
  if (m < 60) return String(m) + " min";
  return String(m / 60) + " h";
}

// Which chats get a row. Running ones are on top, but they never push out one that needs you
// or that you have not come back to
int pick(int n, int *at) {
  int runs = 0, open = 0, k = 0;
  for (int i = 0; i < n; i++) { if (chats[i].st == 2) runs++; else if (chats[i].st < 4) open++; }
  int skipFrom = min(runs, max(1, ROWS - open));
  for (int i = 0; i < n && k < ROWS; i++) if (chats[i].st != 2 || i < skipFrom) at[k++] = i;
  return k;
}

void draw() {
  bool stale = !heardMs || millis() - heardMs > STALE_MS;
  int n = stale ? 0 : chats.size(), count[5] = { 0, 0, 0, 0, 0 };
  for (int i = 0; i < n; i++) count[chats[i].st]++;
  String c;
  auto part = [&](int k, const char *what) { if (k) c += String(c.length() ? "  \xE2\x80\xA2  " : "") + k + what; };
  part(count[0] + count[1], count[0] + count[1] == 1 ? " needs you" : " need you");
  part(count[2], " working");
  part(count[3], " new");
  setText(lblCount, c);
  int at[ROWS];
  n = pick(n, at);
  for (int k = 0; k < ROWS; k++) {
    show(row[k], k < n);
    show(line[k], k && k < n && chats[at[k]].st == 4 && chats[at[k - 1]].st == 4);   // a tinted row is its own border
    show(glow[k], k < n && chats[at[k]].st < 4);
    show(spin[k], k < n && chats[at[k]].st == 2);
    rowKey[k] = 0;
    if (k >= n) continue;
    const Chat &x = chats[at[k]];
    rowKey[k] = x.key;
    uint32_t color = x.st < 2 ? theme::WARN : x.st == 2 ? S_BLUE : x.st == 3 ? theme::GOOD : theme::FAINT;
    lv_obj_set_style_bg_color(bar[k], lv_color_hex(color), 0);
    lv_obj_set_style_bg_color(glow[k], lv_color_mix(lv_color_hex(color), lv_color_hex(theme::CARD_TOP), 52), 0);
    lv_obj_set_style_border_color(glow[k], lv_color_hex(color), 0);
    lv_img_set_src(icon[k], chaticons::image(x.chat));
    lv_obj_set_style_img_recolor(icon[k], lv_color_hex(x.st == 4 ? theme::FAINT : color), 0);
    lv_obj_set_style_bg_color(btnOk[k], lv_color_hex(color), 0);   // a filled check: done, and you have not been back
    if (x.st != 2) lv_obj_set_style_bg_opa(bar[k], LV_OPA_COVER, 0);
    setText(lblName[k], x.name);
    setText(lblState[k], time(nullptr) - x.since < 60 ? String("now") : span(x.since));   // the colour says what it is
    lv_obj_set_style_text_color(lblState[k], lv_color_hex(color), 0);
    lv_obj_set_style_text_color(lblName[k], lv_color_hex(x.st == 4 ? theme::MUTED : theme::TEXT), 0);
    lv_obj_set_style_text_color(lblRes[k], lv_color_hex(x.st == 4 ? theme::FAINT : x.st < 2 ? theme::WARN : theme::MUTED), 0);
    bool button = x.st == 1 || x.st == 3, runs = x.st == 2;
    int right = button || runs ? 336 : 392;   // the check or the ring takes the rest
    lv_obj_update_layout(lblState[k]);
    int w = lv_obj_get_width(lblState[k]);
    lv_obj_set_x(lblState[k], right - w);
    lv_obj_set_width(lblName[k], right - w - 10 - 42);
    lv_obj_set_width(lblRes[k], right - 18);
    setText(lblRes[k], x.res);
    show(btnOk[k], button);
  }
  show(emptyBox, !n);
  if (!n) {
    setText(emptyTitle, stale ? "No word from your Mac" : "Nothing left open");
    setText(emptySub, stale ? "Chats show up here once it is awake" : "Claude isn't working on anything for you");
  }
}

void saveCleared() {
  if (cleared.size() > MAX_CLEARED) cleared.erase(cleared.begin(), cleared.end() - MAX_CLEARED);
  Preferences p;
  if (!p.begin("sessions", false)) return;
  p.putBytes("cleared", cleared.data(), cleared.size() * sizeof(uint64_t));
  p.end();
}

// Running first, then what waits for you, then new and done
void sortChats() {
  auto rank = [](const Chat &c) { return c.st == 2 ? -1 : c.st; };
  std::stable_sort(chats.begin(), chats.end(), [rank](const Chat &a, const Chat &b) { return rank(a) != rank(b) ? rank(a) < rank(b) : a.since > b.since; });
}

// The check: you know about it, so it counts as done
bool clearRow(int k) {
  if (k < 0 || k >= ROWS || !rowKey[k]) return false;
  uint64_t key = rowKey[k];
  cleared.push_back(key);
  saveCleared();
  for (auto &c : chats) if (c.key == key) c.st = 4;
  sortChats();
  draw();
  return true;
}

// From POST /sessions
bool update(const String &body) {
  JsonDocument d;
  if (deserializeJson(d, body) || !d["items"].is<JsonArray>()) return false;
  std::vector<Chat> before;
  before.swap(chats);
  for (JsonObject o : d["items"].as<JsonArray>()) {
    const char *st = o["st"] | "";
    Chat c;
    c.key = news::keyOf(o["k"] | "", "");
    c.st = !strcmp(st, "wait") ? 0 : !strcmp(st, "ask") ? 1 : !strcmp(st, "work") ? 2 : !strcmp(st, "new") ? 3 : 4;
    if ((c.st == 1 || c.st == 3) && has(cleared, c.key)) c.st = 4;
    c.name = news::clean(String(o["name"] | ""));
    c.res = news::clean(String(o["res"] | ""));
    c.since = (time_t)(o["since"] | 0L);
    c.chat = o["chat"] | 0;
    // Each chat's stop is announced once; what was already there at startup isn't
    uint64_t mark = c.st == 0 ? c.key ^ 1 : c.key;
    if (c.st != 2 && !has(announced, mark)) {
      announced.push_back(mark);
      if (announced.size() > MAX_CLEARED) announced.erase(announced.begin());
      if (!first && (o["pop"] | 0)) popUp = true;
    }
    if (c.st == 2) announced.erase(std::remove(announced.begin(), announced.end(), c.key ^ 1), announced.end());
    for (auto &b : before) if (b.key == c.key && (b.st == 2 || b.st == 0) && (c.st == 1 || c.st >= 3)) { flashKey = c.key; flashSet = millis() | 1; flashMs = 0; }
    chats.push_back(c);
  }
  sortChats();
  first = false;
  heardMs = millis();
  page->updatedMs = millis();
  draw();
  return true;
}

// The ring turns and the bar next to it breathes while a chat runs
void turn() {
  static uint32_t last = 0;
  uint32_t now = millis();
  if (now - last < 40) return;
  last = now;
  for (int k = 0; k < ROWS; k++) {
    if (lv_obj_has_flag(spin[k], LV_OBJ_FLAG_HIDDEN)) continue;
    lv_arc_set_rotation(spin[k], now * 360 / 1200 % 360);
    lv_obj_set_style_bg_opa(bar[k], (lv_opa_t)(180 + 75 * sinf(now * 2 * PI / 1800)), 0);
  }
}

// Call from loop(). A chat that just finished lights up once, when the page is in view
void animate(bool visible) {
  if (visible) turn();
  if (!flashKey) return;
  uint32_t now = millis() | 1;
  if (!visible) { if (flashMs || now - flashSet > 120000) { flashKey = 0; show(flash, false); } return; }
  if (!flashMs) flashMs = now + 350;   // after the page slid in
  int t = (int32_t)(now - flashMs), k = -1;
  for (int i = 0; i < ROWS; i++) if (rowKey[i] == flashKey) k = i;
  if (k < 0 || t > 1300) { flashKey = 0; show(flash, false); return; }
  static uint32_t last = 0;
  if (t < 0 || now - last < 40) return;
  last = now;
  float x = t < 180 ? t / 180.0f : 1 - (t - 180) / 1120.0f;
  lv_obj_set_y(flash, 28 + k * ROW_H - 3);
  lv_obj_set_style_bg_color(flash, lv_obj_get_style_bg_color(bar[k], 0), 0);
  lv_obj_set_style_bg_opa(flash, (lv_opa_t)(130 * x), 0);
  show(flash, true);
}

// True once after a longer task finished or a chat stopped for you
bool wantsUp() { bool w = popUp; popUp = false; return w; }

void json(JsonObject o) {
  JsonArray a = o["chats"].to<JsonArray>();
  for (auto &c : chats) {
    JsonObject x = a.add<JsonObject>();
    x["name"] = c.name; x["result"] = c.res; x["state"] = c.st; x["chat"] = c.chat; x["since"] = span(c.since);
  }
  o["cleared"] = cleared.size();
}

void build(Page &p, lv_obj_t *card) {
  page = &p;
  for (lv_obj_t *o : { p.lblTitle, p.lblValue, p.lblText }) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
  Preferences prefs;
  if (prefs.begin("sessions", true)) {
    size_t n = prefs.getBytesLength("cleared") / sizeof(uint64_t);
    if (n) { cleared.resize(n); prefs.getBytes("cleared", cleared.data(), n * sizeof(uint64_t)); }
    prefs.end();
  }
  lblCount = news::label(card, &lv_font_montserrat_12, theme::FAINT);
  lv_obj_align(lblCount, LV_ALIGN_TOP_RIGHT, 0, 1);   // in place of "just now": the Mac reports all the time, and old news is said below
  lv_obj_add_flag(p.lblUpdated, LV_OBJ_FLAG_HIDDEN);
  auto plainBox = [](lv_obj_t *parent, int x, int y, int w, int h) {
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
  };
  auto text = [](lv_obj_t *parent, const lv_font_t *f, uint32_t color, int x, int y, int w) {
    lv_obj_t *l = news::label(parent, f, color);
    lv_obj_set_pos(l, x, y);
    lv_obj_set_size(l, w, lv_font_get_line_height(f));
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    return l;
  };
  for (int k = 0; k < ROWS; k++) {
    glow[k] = plainBox(card, -10, 28 + k * ROW_H - 3, 412, ROW_H - 4);
    lv_obj_set_style_radius(glow[k], 14, 0);
    lv_obj_set_style_bg_color(glow[k], lv_color_mix(lv_color_hex(S_BLUE), lv_color_hex(theme::CARD_TOP), 52), 0);
    lv_obj_set_style_bg_opa(glow[k], LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(glow[k], lv_color_hex(S_BLUE), 0);
    lv_obj_set_style_border_width(glow[k], 1, 0);
    lv_obj_set_style_border_opa(glow[k], 120, 0);
    show(glow[k], false);
  }
  flash = plainBox(card, -10, 28, 412, ROW_H - 4);
  lv_obj_set_style_radius(flash, 14, 0);
  show(flash, false);
  for (int k = 0; k < ROWS; k++) {
    int y = 28 + k * ROW_H;
    line[k] = plainBox(card, 0, y - 5, 392, 1);
    lv_obj_set_style_bg_color(line[k], lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_bg_opa(line[k], LV_OPA_10, 0);
    row[k] = plainBox(card, 0, y, 392, ROW_H - 8);
    bar[k] = plainBox(row[k], 0, 6, 5, 48);
    lv_obj_set_style_radius(bar[k], 3, 0);
    lv_obj_set_style_bg_opa(bar[k], LV_OPA_COVER, 0);
    lblName[k] = text(row[k], &lv_font_montserrat_18, theme::TEXT, 42, 7, 294);
    icon[k] = lv_img_create(row[k]);
    lv_obj_set_pos(icon[k], 17, 9);
    lv_obj_set_style_img_recolor_opa(icon[k], LV_OPA_COVER, 0);
    lblState[k] = news::label(row[k], &lv_font_montserrat_14, theme::MUTED);
    lv_obj_set_pos(lblState[k], 18, 10);
    lblRes[k] = text(row[k], &lv_font_montserrat_14, theme::MUTED, 18, 34, 318);
    lv_obj_t *a = spin[k] = lv_arc_create(row[k]);
    lv_obj_remove_style_all(a);
    lv_obj_set_size(a, 28, 28);
    lv_obj_set_pos(a, 356, 16);
    lv_obj_clear_flag(a, LV_OBJ_FLAG_CLICKABLE);
    lv_arc_set_bg_angles(a, 0, 270);
    lv_obj_set_style_arc_width(a, 4, 0);
    lv_obj_set_style_arc_rounded(a, true, 0);
    lv_obj_set_style_arc_color(a, lv_color_hex(S_BLUE), 0);
    show(a, false);
    lv_obj_t *b = btnOk[k] = lv_btn_create(row[k]);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, 44, 44);
    lv_obj_set_pos(b, 348, 8);
    lv_obj_set_ext_click_area(b, 6);
    lv_obj_set_style_radius(b, 22, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x3A475C), LV_STATE_PRESSED);
    lv_obj_add_event_cb(b, [](lv_event_t *e) { clearRow((int)(intptr_t)lv_event_get_user_data(e)); }, LV_EVENT_CLICKED, (void *)(intptr_t)k);
    lv_obj_t *ok = news::label(b, &lv_font_montserrat_18, 0x10141C);
    lv_label_set_text(ok, LV_SYMBOL_OK);
    lv_obj_center(ok);
  }
  emptyBox = plainBox(card, 0, 100, 392, 90);
  emptyTitle = news::label(emptyBox, &lv_font_montserrat_26, theme::TEXT);
  emptySub = news::label(emptyBox, &lv_font_montserrat_16, theme::MUTED);
  for (lv_obj_t *l : { emptyTitle, emptySub }) { lv_obj_set_width(l, 392); lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0); }
  lv_obj_set_y(emptySub, 44);
  draw();
}

void tick() {
  static uint32_t last = 0;
  if (millis() - last > 5000) { last = millis(); draw(); }
}

}  // namespace sessions
