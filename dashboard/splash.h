#pragma once
// What you see when the device or the screen goes on or off, above everything else:
//   welcome()  switching on: "Welcome", then the dashboard
//   goodbye()  switching off
//   sleep()    screen off with one click: a moon
//   holding()  the ring that fills while the button is held
// The first three run on their own, with the main loop waiting (at most 2 s), and mostly change
// the panel's light instead of the picture. So nothing else can make them stutter.
#include <lvgl.h>
#include "displaychip.h"
#include "page.h"

namespace splash {

bool shown = false, testing = false;
uint32_t testMs = 0;
int worstMs = 0;                   // longest gap between two steps of the last one, GET /perf
lv_obj_t *root, *scene, *text, *line, *moon, *hold, *holdRing;

bool covering() { return shown; }

void show(lv_obj_t *o, bool on) {
  if (on == !lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
  if (on) lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

void hide() { shown = testing = false; show(root, false); }

// ---- light ----
bool fade(int from, int to, uint32_t ms) {
  uint32_t t0 = millis(), last = t0;
  int at = -1;
  for (;;) {
    uint32_t t = millis() - t0;
    if (t >= ms) break;
    float x = (float)t / ms;
    x = to > from ? x * x : 1 - (1 - x) * (1 - x);   // slower near the dark end, where the eye notices steps most
    int v = from + lroundf((to - from) * x);
    if (v != at) displaychip::light(at = v); else delay(5);
    worstMs = max(worstMs, (int)(millis() - last));
    last = millis();
  }
  return displaychip::light(to);
}

// ---- pictures ----
void picture(const char *words, bool withMoon) {
  shown = true;
  show(hold, false);
  show(scene, true);
  show(moon, withMoon);
  show(line, !withMoon);
  lv_label_set_text(text, words);
  lv_obj_set_style_text_font(text, withMoon ? &lv_font_montserrat_20 : &lv_font_montserrat_48, 0);
  lv_obj_set_style_text_color(text, lv_color_hex(withMoon ? theme::MUTED : theme::TEXT), 0);
  lv_obj_align(text, LV_ALIGN_CENTER, 0, withMoon ? 62 : -12);
  lv_obj_set_width(line, 0);
  show(root, true);
  lv_obj_move_foreground(root);
}

void grow(uint32_t ms) {           // the line under the word
  uint32_t t0 = millis(), last = t0;
  for (bool end = false; !end;) {
    uint32_t t = millis() - t0;
    end = t >= ms;
    float x = end ? 1 : (float)t / ms;
    lv_obj_set_width(line, lroundf(180 * (1 - (1 - x) * (1 - x))));
    lv_refr_now(NULL);
    delay(5);
    worstMs = max(worstMs, (int)(millis() - last));
    last = millis();
  }
}

// The light is at "level" afterwards, with the dashboard showing.
void welcome(int level) {
  worstMs = 0;
  picture("Welcome", false);
  lv_refr_now(NULL);
  fade(0, level, 350);
  grow(500);
  delay(450);
  fade(level, 0, 250);
  hide();
  lv_refr_now(NULL);               // drawn in the dark
  fade(0, level, 400);
}

// Both end in the dark; the caller puts the black cover up or turns the device off
void leave(const char *words, bool withMoon, int level, uint32_t stay) {
  worstMs = 0;
  fade(level, 0, 220);
  picture(words, withMoon);
  lv_refr_now(NULL);
  int soft = max(5, level * 6 / 10);
  fade(0, soft, 260);
  if (!withMoon) grow(300);
  delay(stay);
  fade(soft, 0, 450);
}
void goodbye(int level) { leave("Goodbye", false, level, 350); }
void sleep(int level) { leave("Sleeping", true, level, 450); }

// While the button is held; done: 0 to 1, below 0: let go again
void holding(float done) {
  if (done < 0) { if (shown) hide(); return; }
  if (!shown) {
    shown = true;
    show(scene, false);
    show(hold, true);
    show(root, true);
    lv_obj_move_foreground(root);
  }
  lv_arc_set_value(holdRing, lroundf(100 * min(1.0f, done)));
}

// POST /test/splash?show=...: stays for 10 s, to look at it
void test(const char *words, bool withMoon) {
  picture(words, withMoon);
  lv_obj_set_width(line, 180);
  testing = true;
  testMs = millis();
}
void tick() { if (testing && millis() - testMs > 10000) hide(); }

lv_obj_t *disc(lv_obj_t *parent, int size, uint32_t color, int x, int y) {
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_set_size(o, size, size);
  lv_obj_align(o, LV_ALIGN_CENTER, x, y);
  lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
  return o;
}

void build() {
  root = lv_obj_create(lv_layer_sys());
  lv_obj_remove_style_all(root);
  lv_obj_set_size(root, 480, 480);
  lv_obj_clear_flag(root, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(root, LV_OBJ_FLAG_CLICKABLE);    // no touches below while something is shown

  scene = lv_obj_create(root);
  lv_obj_remove_style_all(scene);
  lv_obj_set_size(scene, 480, 480);
  lv_obj_clear_flag(scene, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_opa(scene, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(scene, lv_color_hex(0x000000), 0);
  text = lv_label_create(scene);
  line = lv_obj_create(scene);
  lv_obj_remove_style_all(line);
  lv_obj_set_size(line, 0, 4);
  lv_obj_align(line, LV_ALIGN_CENTER, 0, 34);
  lv_obj_set_style_radius(line, 2, 0);
  lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(line, lv_color_hex(theme::GOOD), 0);
  moon = lv_obj_create(scene);
  lv_obj_remove_style_all(moon);
  lv_obj_set_size(moon, 100, 100);
  lv_obj_align(moon, LV_ALIGN_CENTER, 0, -20);
  disc(moon, 84, 0xFFE3A3, 0, 0);
  disc(moon, 74, 0x000000, 22, -14);

  hold = lv_obj_create(root);
  lv_obj_remove_style_all(hold);
  lv_obj_set_size(hold, 240, 250);
  lv_obj_center(hold);
  lv_obj_clear_flag(hold, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_radius(hold, 28, 0);
  lv_obj_set_style_bg_opa(hold, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(hold, lv_color_hex(theme::BG_TOP), 0);
  lv_obj_set_style_border_width(hold, 1, 0);
  lv_obj_set_style_border_color(hold, lv_color_hex(0x3A475C), 0);
  holdRing = lv_arc_create(hold);
  lv_obj_remove_style(holdRing, NULL, LV_PART_KNOB);
  lv_obj_clear_flag(holdRing, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_size(holdRing, 130, 130);
  lv_obj_align(holdRing, LV_ALIGN_TOP_MID, 0, 30);
  for (int part : { (int)LV_PART_MAIN, (int)LV_PART_INDICATOR }) {
    lv_obj_set_style_arc_width(holdRing, 10, part);
    lv_obj_set_style_arc_rounded(holdRing, true, part);
    lv_obj_set_style_arc_color(holdRing, lv_color_hex(part == LV_PART_MAIN ? theme::TILE : theme::WARN), part);
  }
  lv_arc_set_bg_angles(holdRing, 0, 360);
  lv_arc_set_rotation(holdRing, 270);
  lv_arc_set_range(holdRing, 0, 100);
  lv_obj_t *icon = lv_label_create(hold);
  lv_obj_set_style_text_font(icon, &lv_font_montserrat_34, 0);
  lv_obj_set_style_text_color(icon, lv_color_hex(theme::TEXT), 0);
  lv_label_set_text(icon, LV_SYMBOL_POWER);
  lv_obj_align_to(icon, holdRing, LV_ALIGN_CENTER, 0, 0);
  lv_obj_t *words = lv_label_create(hold);
  lv_obj_set_style_text_font(words, &lv_font_montserrat_18, 0);
  lv_obj_set_style_text_color(words, lv_color_hex(theme::MUTED), 0);
  lv_label_set_text(words, "Hold to turn off");
  lv_obj_align(words, LV_ALIGN_BOTTOM_MID, 0, -28);
  show(root, false);
}

}  // namespace splash
