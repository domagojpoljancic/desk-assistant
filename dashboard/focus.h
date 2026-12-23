#pragma once
// Focus mode: a quiet full-screen clock. Any tap closes it. A Teams call still
// shows on top, and the clock is back when the call ends.
#include "clock.h"
#include <lvgl.h>
#include <time.h>
#include <math.h>
#include "page.h"

namespace focus {

const int C = 180;                 // center of the 360 px clock face
lv_obj_t *root, *hands[3], *dateLbl;
lv_point_t pts[3][2];              // hour, minute, second
bool on = false;
int shownSec = -1;

void setHand(int i, float turn, int length, int tail) {
  float a = turn * 2 * PI;
  pts[i][0] = { (lv_coord_t)lroundf(C - sinf(a) * tail), (lv_coord_t)lroundf(C + cosf(a) * tail) };
  pts[i][1] = { (lv_coord_t)lroundf(C + sinf(a) * length), (lv_coord_t)lroundf(C - cosf(a) * length) };
  lv_line_set_points(hands[i], pts[i], 2);
}

void draw() {
  struct tm t;
  if (!localNow(&t) || t.tm_sec == shownSec) return;
  shownSec = t.tm_sec;
  setHand(0, (t.tm_hour % 12 + t.tm_min / 60.0f) / 12, 84, 0);
  setHand(1, (t.tm_min + t.tm_sec / 60.0f) / 60, 130, 0);
  setHand(2, t.tm_sec / 60.0f, 140, 26);
  char b[40];
  strftime(b, sizeof b, "%a, %d.%m.", &t);
  if (strcmp(b, lv_label_get_text(dateLbl))) lv_label_set_text(dateLbl, b);
}

void set(bool active) {
  on = active;
  if (on) {
    shownSec = -1;
    draw();
    lv_obj_clear_flag(root, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(root);
  } else lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
}

void dot(lv_obj_t *parent, int cx, int cy, int size, uint32_t color) {
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_set_size(o, size, size);
  lv_obj_set_pos(o, cx - size / 2, cy - size / 2);
  lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
  lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
}

void build(lv_event_cb_t onTap) {
  root = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(root);
  lv_obj_set_size(root, 480, 480);
  lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(root, lv_color_hex(0x05070B), 0);
  lv_obj_clear_flag(root, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(root, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(root, onTap, LV_EVENT_CLICKED, NULL);

  lv_obj_t *face = lv_obj_create(root);
  lv_obj_remove_style_all(face);
  lv_obj_set_size(face, 2 * C, 2 * C);
  lv_obj_align(face, LV_ALIGN_TOP_MID, 0, 34);
  lv_obj_clear_flag(face, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(face, LV_OBJ_FLAG_SCROLLABLE);
  for (int i = 0; i < 12; i++) {
    float a = i * PI / 6;
    dot(face, lroundf(C + sinf(a) * 166), lroundf(C - cosf(a) * 166), i % 3 ? 6 : 12, i % 3 ? 0x3A4352 : theme::MUTED);
  }
  const uint32_t colors[] = { theme::TEXT, theme::TEXT, theme::GOOD };
  const int widths[] = { 11, 7, 3 };
  for (int i = 0; i < 3; i++) {
    hands[i] = lv_line_create(face);
    lv_obj_set_style_line_width(hands[i], widths[i], 0);
    lv_obj_set_style_line_color(hands[i], lv_color_hex(colors[i]), 0);
    lv_obj_set_style_line_rounded(hands[i], true, 0);
  }
  dot(face, C, C, 16, theme::GOOD);

  dateLbl = lv_label_create(root);
  lv_obj_set_style_text_font(dateLbl, &lv_font_montserrat_20, 0);
  lv_obj_set_style_text_color(dateLbl, lv_color_hex(theme::MUTED), 0);
  lv_label_set_text(dateLbl, "");
  lv_obj_align(dateLbl, LV_ALIGN_BOTTOM_MID, 0, -30);
  lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
}

void tick() { if (on) draw(); }

}  // namespace focus
