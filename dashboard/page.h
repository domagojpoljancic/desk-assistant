#pragma once
#include <lvgl.h>

// One rotating dashboard page. (Kept in a header so Arduino's
// auto-generated prototypes can see the type.)
struct Page {
  const char *id;
  uint32_t accent;
  const char *eyebrow;                // small uppercase label at the top
  const char *title, *value, *text;   // placeholder content
  lv_obj_t *lblEyebrow, *lblTitle, *lblValue, *lblText, *lblUpdated, *dot;
  uint32_t updatedMs;
  bool on;                            // listed in config.h (weather: always)
};

// A swipe that starts on a button still ends as a click for LVGL. Buttons in the swipe area
// call tapStart on LV_EVENT_PRESSED and act only if tapClean() on LV_EVENT_CLICKED.
inline lv_point_t tapFrom;
inline void tapStart(lv_event_t *) { lv_indev_get_point(lv_indev_get_act(), &tapFrom); }
inline bool tapClean() {
  lv_point_t p;
  lv_indev_get_point(lv_indev_get_act(), &p);
  return abs(p.x - tapFrom.x) <= 15 && abs(p.y - tapFrom.y) <= 15;
}

// Shared palette
namespace theme {
// Solid fills: gradients cost a lot of render time on this board
const uint32_t BG_TOP = 0x0D121B, BG_BOTTOM = 0x0D121B;
const uint32_t CARD_TOP = 0x19202B, CARD_BOTTOM = 0x19202B;
const uint32_t TILE = 0x222B39;
const uint32_t TEXT = 0xF3F5F9, MUTED = 0x8F99AB, FAINT = 0x5D6778;
const uint32_t GOOD = 0x5EE6B0, WARN = 0xF2B84B;
}
