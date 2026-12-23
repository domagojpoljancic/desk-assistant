#pragma once
// Full-screen call status, on top of everything: muted / mic on / in a call,
// plus call timer, camera on/off and a warning while the screen is shared.
// The Mac agent repeats the state every few seconds; if it goes quiet, the
// screen returns to the dashboard by itself.
#include "clock.h"
#include <lvgl.h>
#include <time.h>
#include "page.h"
#include "events.h"

namespace callscreen {

enum State { OFF, INCALL, MUTED, LIVE };
const char *NAMES[] = { "off", "incall", "muted", "live" };
const uint32_t TIMEOUT_MS = 20000;

State state = OFF;
uint32_t heardMs = 0;
lv_obj_t *root, *clockLbl, *circle, *head, *stem, *base, *arc, *slashBg, *slash, *title, *timerLbl, *cam, *camBody, *camLens, *camSlashBg, *camSlash, *share;
const lv_point_t SLASH[] = { { 0, 0 }, { 116, 116 } };

const lv_point_t CAM_SLASH[] = { { 0, 0 }, { 46, 46 } };
lv_color_t lensColor;

// The camera's lens: a filled shape that widens to the right
void drawLens(lv_event_t *e) {
  lv_area_t a;
  lv_obj_get_coords(lv_event_get_target(e), &a);
  lv_coord_t mid = (a.y1 + a.y2) / 2;
  lv_point_t p[] = { { a.x1, (lv_coord_t)(mid - 4) }, { a.x2, a.y1 }, { a.x2, a.y2 }, { a.x1, (lv_coord_t)(mid + 4) } };
  lv_draw_rect_dsc_t fill;
  lv_draw_rect_dsc_init(&fill);
  fill.bg_color = lensColor;
  lv_draw_polygon(lv_event_get_draw_ctx(e), &fill, p, 4);
}


int camera = -1;          // -1 unknown (not shown), 0 off, 1 on
bool sharing = false;
bool timed = false;
uint32_t startMs = 0;     // when the call began, on this board's clock

bool active() { return state != OFF; }

// "Hidden": the call goes on, but the normal screens are shown, with a small
// indicator in the header. Tapping it brings this screen back.
bool hidden = false;
bool covering() { return state != OFF && !hidden; }   // is the full call screen on top?

lv_obj_t *pill, *pillHead, *pillStem, *pillBase, *pillArc, *pillSlashBg, *pillSlash, *pillTitle, *pillSub;
const lv_point_t PILL_SLASH[] = { { 0, 0 }, { 26, 26 } };

lv_obj_t *pillShape(int x, int y, int w, int h, int radius) {
  lv_obj_t *o = lv_obj_create(pill);
  lv_obj_remove_style_all(o);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
  lv_obj_set_style_radius(o, radius, 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
  return o;
}

void placePill(bool corner) {   // next to the clock; in the corner on the focus clock
  lv_obj_set_pos(pill, corner ? 10 : 120, 12);   // between the clock and the temperature
  lv_obj_move_foreground(pill);
}

void buildPill(lv_event_cb_t onTap) {
  pill = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(pill);
  lv_obj_set_size(pill, 106, 50);
  lv_obj_set_ext_click_area(pill, 6);
  lv_obj_set_style_radius(pill, 16, 0);
  lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
  lv_obj_clear_flag(pill, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(pill, onTap, LV_EVENT_CLICKED, NULL);
  // small microphone
  pillHead = pillShape(13, 9, 10, 19, 5);
  pillArc = lv_arc_create(pill);
  lv_obj_remove_style_all(pillArc);
  lv_obj_set_size(pillArc, 20, 20);
  lv_obj_set_pos(pillArc, 8, 13);
  lv_arc_set_bg_angles(pillArc, 0, 180);
  lv_obj_set_style_arc_width(pillArc, 3, LV_PART_MAIN);
  lv_obj_clear_flag(pillArc, LV_OBJ_FLAG_CLICKABLE);
  pillStem = pillShape(17, 33, 3, 6, 0);
  pillBase = pillShape(12, 38, 13, 3, 1);
  for (lv_obj_t **l : { &pillSlashBg, &pillSlash }) {
    *l = lv_line_create(pill);
    lv_line_set_points(*l, PILL_SLASH, 2);
    lv_obj_set_pos(*l, 5, 11);
    lv_obj_set_style_line_rounded(*l, true, 0);
    lv_obj_set_style_line_width(*l, l == &pillSlash ? 3 : 7, 0);
  }
  pillTitle = lv_label_create(pill);
  lv_obj_set_style_text_font(pillTitle, &lv_font_montserrat_18, 0);
  lv_obj_set_style_text_color(pillTitle, lv_color_hex(theme::TEXT), 0);
  lv_obj_set_pos(pillTitle, 36, 7);
  pillSub = lv_label_create(pill);
  lv_obj_set_style_text_font(pillSub, &lv_font_montserrat_12, 0);
  lv_label_set_text(pillSub, "");
  lv_obj_set_pos(pillSub, 36, 30);
  placePill(false);
  lv_obj_add_flag(pill, LV_OBJ_FLAG_HIDDEN);
}

void drawPill() {
  bool live = state == LIVE, muted = state == MUTED;
  uint32_t bg = live ? 0xB3261E : 0x222B39;
  uint32_t mic = live ? 0xFFFFFF : muted ? theme::MUTED : theme::GOOD;
  lv_obj_set_style_bg_color(pill, lv_color_hex(bg), 0);
  for (lv_obj_t *o : { pillHead, pillStem, pillBase }) lv_obj_set_style_bg_color(o, lv_color_hex(mic), 0);
  lv_obj_set_style_arc_color(pillArc, lv_color_hex(mic), LV_PART_MAIN);
  lv_obj_set_style_line_color(pillSlashBg, lv_color_hex(bg), 0);
  lv_obj_set_style_line_color(pillSlash, lv_color_hex(0xFF6B5E), 0);
  for (lv_obj_t *o : { pillSlashBg, pillSlash }) {
    if (muted) lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
  }
  lv_label_set_text(pillTitle, live ? "Mic on" : muted ? "Muted" : "In a call");
  // sharing the screen stays visible here too: yellow frame and text
  lv_obj_set_style_border_width(pill, sharing ? 3 : 0, 0);
  lv_obj_set_style_border_color(pill, lv_color_hex(0xFFD23F), 0);
  lv_obj_set_style_text_color(pillSub, lv_color_hex(sharing ? 0xFFD23F : live ? 0xFFD9D5 : theme::MUTED), 0);
}

void pillText() {   // second line: call length, or the sharing warning
  const char *t = sharing ? "SHARING" : lv_label_get_text(timerLbl);
  if (strcmp(t, lv_label_get_text(pillSub))) lv_label_set_text(pillSub, t);
}

lv_obj_t *shape(int x, int y, int w, int h, int radius) {
  lv_obj_t *o = lv_obj_create(circle);
  lv_obj_remove_style_all(o);
  lv_obj_set_size(o, w, h);
  lv_obj_align(o, LV_ALIGN_CENTER, x, y);
  lv_obj_set_style_radius(o, radius, 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  return o;
}

lv_obj_t *line(int width) {
  lv_obj_t *l = lv_line_create(circle);
  lv_line_set_points(l, SLASH, 2);
  lv_obj_set_pos(l, (210 - 116) / 2, (210 - 116) / 2);   // centered by its points, not its width
  lv_obj_set_style_line_width(l, width, 0);
  lv_obj_set_style_line_rounded(l, true, 0);
  return l;
}

lv_obj_t *text(const lv_font_t *font, int y) {
  lv_obj_t *l = lv_label_create(root);
  lv_obj_set_style_text_font(l, font, 0);
  lv_label_set_text(l, "");
  lv_obj_align(l, LV_ALIGN_TOP_MID, 0, y);
  return l;
}

void setHidden(bool h);

// Bottom of the call screen: the next meeting after this one
lv_obj_t *nextBox, *nextCap, *nextTitle;

long callSeconds() { return timed ? (long)((millis() - startMs) / 1000) : 0; }

void showNext(bool known, const String &title, const String &when, bool soon) {
  if (!known || state == OFF) { lv_obj_add_flag(nextBox, LV_OBJ_FLAG_HIDDEN); return; }
  lv_obj_clear_flag(nextBox, LV_OBJ_FLAG_HIDDEN);
  bool none = !title.length();
  // While the yellow sharing bar is up, the strip is a single slim line above it
  int h = sharing ? 32 : 66, y = sharing ? 389 : 402;
  if (lv_obj_get_y(nextBox) != y || lv_obj_get_height(nextBox) != h) {
    lv_obj_set_pos(nextBox, 16, y);
    lv_obj_set_size(nextBox, 448, h);
  }
  String cap = none ? String("") : sharing ? when : "NEXT  \xE2\x80\xA2  " + when;
  String text = none ? String("No more accepted meetings today") : title;
  if (strcmp(lv_label_get_text(nextCap), cap.c_str())) lv_label_set_text(nextCap, cap.c_str());
  if (strcmp(lv_label_get_text(nextTitle), text.c_str())) lv_label_set_text(nextTitle, text.c_str());
  uint32_t accent = soon ? 0xF2B84B : 0xA78BFA;
  lv_obj_set_style_text_color(nextCap, lv_color_hex(accent), 0);
  lv_obj_set_style_text_color(nextTitle, lv_color_hex(none ? theme::MUTED : theme::TEXT), 0);
  if (sharing) {
    lv_obj_align(nextCap, LV_ALIGN_LEFT_MID, 14, 0);
    lv_obj_set_width(nextTitle, none ? 420 : 300);
    lv_obj_align(nextTitle, LV_ALIGN_LEFT_MID, none ? 14 : 130, 0);
  } else {
    lv_obj_align(nextCap, LV_ALIGN_TOP_LEFT, 16, 10);
    lv_obj_set_width(nextTitle, 416);
    lv_obj_align(nextTitle, LV_ALIGN_TOP_LEFT, 16, none ? 22 : 34);
  }
}

void build() {
  root = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(root);
  lv_obj_set_size(root, 480, 480);
  lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
  lv_obj_clear_flag(root, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(root, LV_OBJ_FLAG_CLICKABLE);   // keep touches off the pages below

  clockLbl = text(&lv_font_montserrat_24, 20);

  circle = lv_obj_create(root);
  lv_obj_remove_style_all(circle);
  lv_obj_set_size(circle, 210, 210);
  lv_obj_align(circle, LV_ALIGN_TOP_MID, 0, 58);
  lv_obj_set_style_radius(circle, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_opa(circle, LV_OPA_COVER, 0);
  lv_obj_clear_flag(circle, LV_OBJ_FLAG_CLICKABLE);

  // Microphone: head, holder, stem, base
  head = shape(0, -26, 48, 84, 24);
  arc = lv_arc_create(circle);
  lv_obj_remove_style_all(arc);
  lv_obj_set_size(arc, 84, 84);
  lv_obj_align(arc, LV_ALIGN_CENTER, 0, -8);
  lv_arc_set_bg_angles(arc, 0, 180);
  lv_obj_set_style_arc_width(arc, 8, LV_PART_MAIN);
  lv_obj_set_style_arc_rounded(arc, true, LV_PART_MAIN);
  lv_obj_clear_flag(arc, LV_OBJ_FLAG_CLICKABLE);
  stem = shape(0, 44, 8, 24, 0);
  base = shape(0, 58, 48, 8, 4);
  slashBg = line(24);
  slash = line(9);

  title = text(&lv_font_montserrat_48, 292);
  timerLbl = text(&lv_font_montserrat_28, 356);

  // Camera: a badge on the edge of the microphone circle, with a ring around it
  cam = lv_obj_create(root);
  lv_obj_remove_style_all(cam);
  lv_obj_set_size(cam, 98, 98);
  lv_obj_align(cam, LV_ALIGN_TOP_MID, 80, 182);
  lv_obj_set_style_radius(cam, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_opa(cam, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(cam, 7, 0);
  lv_obj_clear_flag(cam, LV_OBJ_FLAG_CLICKABLE);
  camBody = lv_obj_create(cam);
  lv_obj_remove_style_all(camBody);
  lv_obj_set_size(camBody, 33, 28);
  lv_obj_align(camBody, LV_ALIGN_CENTER, -8, 0);
  lv_obj_set_style_radius(camBody, 7, 0);
  lv_obj_set_style_bg_opa(camBody, LV_OPA_COVER, 0);
  camLens = lv_obj_create(cam);
  lv_obj_remove_style_all(camLens);
  lv_obj_set_size(camLens, 13, 23);
  lv_obj_align(camLens, LV_ALIGN_CENTER, 18, 0);
  lv_obj_add_event_cb(camLens, drawLens, LV_EVENT_DRAW_MAIN, NULL);
  for (lv_obj_t **l : { &camSlashBg, &camSlash }) {
    *l = lv_line_create(cam);
    lv_line_set_points(*l, CAM_SLASH, 2);
    lv_obj_set_pos(*l, (84 - 46) / 2, (84 - 46) / 2);   // inside the ring
    lv_obj_set_style_line_rounded(*l, true, 0);
    lv_obj_set_style_line_width(*l, l == &camSlash ? 5 : 13, 0);
  }

  // Sharing warning: yellow bar along the bottom
  share = lv_label_create(root);
  lv_obj_set_size(share, 480, 58);
  lv_obj_align(share, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_set_style_bg_opa(share, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(share, lv_color_hex(0xFFD23F), 0);
  lv_obj_set_style_text_color(share, lv_color_hex(0x10141C), 0);
  lv_obj_set_style_text_font(share, &lv_font_montserrat_24, 0);
  lv_obj_set_style_text_align(share, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_pad_top(share, 15, 0);
  lv_label_set_text(share, LV_SYMBOL_WARNING "  Sharing your screen");

  lv_obj_t *back = lv_obj_create(root);   // leave this screen; the call goes on
  lv_obj_remove_style_all(back);
  lv_obj_set_size(back, 112, 48);
  lv_obj_set_pos(back, 14, 12);
  lv_obj_set_ext_click_area(back, 8);
  lv_obj_set_style_radius(back, 24, 0);
  lv_obj_set_style_bg_color(back, lv_color_hex(0x000000), 0);
  lv_obj_set_style_bg_opa(back, LV_OPA_30, 0);
  lv_obj_set_style_bg_opa(back, LV_OPA_60, LV_STATE_PRESSED);
  lv_obj_clear_flag(back, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(back, [](lv_event_t *) { setHidden(true); }, LV_EVENT_CLICKED, NULL);
  lv_obj_t *bl = lv_label_create(back);
  lv_label_set_text(bl, LV_SYMBOL_LEFT "  Hide");
  lv_obj_set_style_text_font(bl, &lv_font_montserrat_18, 0);
  lv_obj_set_style_text_color(bl, lv_color_hex(theme::TEXT), 0);
  lv_obj_center(bl);
  buildPill([](lv_event_t *) { setHidden(false); });

  nextBox = lv_obj_create(root);
  lv_obj_remove_style_all(nextBox);
  lv_obj_set_style_radius(nextBox, 18, 0);
  lv_obj_set_style_bg_color(nextBox, lv_color_hex(0x000000), 0);
  lv_obj_set_style_bg_opa(nextBox, LV_OPA_40, 0);
  lv_obj_clear_flag(nextBox, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(nextBox, LV_OBJ_FLAG_SCROLLABLE);
  nextCap = lv_label_create(nextBox);
  lv_obj_set_style_text_font(nextCap, &lv_font_montserrat_14, 0);
  lv_label_set_text(nextCap, "");
  nextTitle = lv_label_create(nextBox);
  lv_obj_set_style_text_font(nextTitle, &lv_font_montserrat_18, 0);
  lv_obj_set_height(nextTitle, 22);
  lv_label_set_long_mode(nextTitle, LV_LABEL_LONG_DOT);
  lv_label_set_text(nextTitle, "");
  lv_obj_add_flag(nextBox, LV_OBJ_FLAG_HIDDEN);

  lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
}

void draw() {
  if (state == OFF) { hidden = false; lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(pill, LV_OBJ_FLAG_HIDDEN); return; }
  drawPill();
  pillText();
  bool live = state == LIVE, muted = state == MUTED;
  uint32_t bg = theme::BG_TOP;   // same calm background in every state; only the mic circle turns red
  uint32_t disc = live ? 0xD9453B : theme::TILE;
  uint32_t mic = live ? 0xFFFFFF : muted ? theme::MUTED : theme::GOOD;
  lv_obj_set_style_bg_color(root, lv_color_hex(bg), 0);
  lv_obj_set_style_bg_color(circle, lv_color_hex(disc), 0);
  for (lv_obj_t *o : { head, stem, base }) lv_obj_set_style_bg_color(o, lv_color_hex(mic), 0);
  lv_obj_set_style_arc_color(arc, lv_color_hex(mic), LV_PART_MAIN);
  lv_obj_set_style_line_color(slashBg, lv_color_hex(disc), 0);
  lv_obj_set_style_line_color(slash, lv_color_hex(0xFF6B5E), 0);
  for (lv_obj_t *o : { slashBg, slash }) {
    if (muted) lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
  }
  lv_obj_set_style_text_color(clockLbl, lv_color_hex(theme::TEXT), 0);
  lv_obj_set_style_text_color(title, lv_color_hex(theme::TEXT), 0);
  lv_obj_set_style_text_color(timerLbl, lv_color_hex(theme::MUTED), 0);
  lv_label_set_text(title, live ? "Mic is on" : muted ? "Muted" : "In a call");

  // Same language as the mic: red = people can see you, grey and crossed out = off
  if (camera < 0) lv_obj_add_flag(cam, LV_OBJ_FLAG_HIDDEN); else lv_obj_clear_flag(cam, LV_OBJ_FLAG_HIDDEN);
  bool on = camera == 1;
  uint32_t camDisc = on ? 0xD9453B : 0x2E394A;
  uint32_t camInk = on ? 0xFFFFFF : theme::MUTED;
  lensColor = lv_color_hex(camInk);
  lv_obj_set_style_bg_color(cam, lv_color_hex(camDisc), 0);
  lv_obj_set_style_border_color(cam, lv_color_hex(bg), 0);
  lv_obj_set_style_bg_color(camBody, lv_color_hex(camInk), 0);
  lv_obj_invalidate(camLens);
  lv_obj_set_style_line_color(camSlashBg, lv_color_hex(camDisc), 0);
  lv_obj_set_style_line_color(camSlash, lv_color_hex(0xFF6B5E), 0);
  for (lv_obj_t *o : { camSlashBg, camSlash }) {
    if (on) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN);
  }
  if (sharing) lv_obj_clear_flag(share, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(share, LV_OBJ_FLAG_HIDDEN);
  if (hidden) {
    lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(pill, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(pill, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(root, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(root);
  }
}

void setHidden(bool h) {
  if (state == OFF) return;
  hidden = h;
  draw();
  if (hidden) lv_obj_move_foreground(pill);
}

void drawTimer() {
  char b[16] = "";
  if (timed) {
    uint32_t s = (millis() - startMs) / 1000;
    if (s >= 3600) snprintf(b, sizeof b, "%lu:%02lu:%02lu", s / 3600, s / 60 % 60, s % 60);
    else snprintf(b, sizeof b, "%lu:%02lu", s / 60, s % 60);
  }
  if (strcmp(b, lv_label_get_text(timerLbl))) lv_label_set_text(timerLbl, b);
}

// cam: -1 unknown, 0 off, 1 on. secs: call length so far, -1 unknown.
void set(State s, int camNow = -1, bool shareNow = false, long secs = -1) {
  heardMs = millis();
  timed = secs >= 0;
  if (timed) {   // follow the Mac, but don't let the display jump for tiny differences
    uint32_t began = millis() - (uint32_t)secs * 1000;
    if (state == OFF || abs((int32_t)(began - startMs)) > 1500) startMs = began;
  }
  if (s == state && camNow == camera && shareNow == sharing) return;
  if ((s == OFF) != (state == OFF)) events::add(s == OFF ? "call ended" : "call started");
  state = s; camera = camNow; sharing = shareNow;
  drawTimer();
  draw();
}

bool setByName(const String &name, int camNow, bool shareNow, long secs) {
  for (int i = 0; i < 4; i++) if (name == NAMES[i]) { set((State)i, camNow, shareNow, secs); return true; }
  return false;
}

void tick() {
  if (state == OFF) return;
  if (millis() - heardMs > TIMEOUT_MS) { set(OFF); return; }
  static uint32_t last = 0;
  if (millis() - last < 200) return;
  last = millis();
  drawTimer();
  pillText();
  struct tm t;
  if (!localNow(&t)) return;
  char b[6];
  strftime(b, sizeof b, "%H:%M", &t);
  if (strcmp(b, lv_label_get_text(clockLbl))) lv_label_set_text(clockLbl, b);
}

}  // namespace callscreen
