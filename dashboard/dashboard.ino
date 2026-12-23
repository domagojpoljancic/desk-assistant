// Desk dashboard: rotating pages, clock, push API. Your choices are in config.h.
//
// Pages: those in config.h rotate every ROTATE_SECONDS, after the first data has loaded. Weather is
// outside the rotation: the temperature button in the header opens it.
// swipe to change by hand (rotation then pauses for a while).
//
// Push to any page (fields are optional; the page is shown right away):
//   curl -X POST http://dashboard.local/widget/claude -d '{"value":"1.2M","text":"tokens today"}'
//   curl -X POST http://dashboard.local/show/news            (jump to a page)
//   curl http://dashboard.local/                             (status JSON)

#include "clock.h"
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <ArduinoJson.h>
#include <time.h>
#include <lvgl.h>
#include <Arduino_GFX_Library.h>
#include <Wire.h>
#include "HWCDC.h"
#include "TouchDrvGT911.hpp"
#include "WS_CH32_IO.h"
#include "secrets.h"
#include "settings.h"
#include "events.h"
#include <esp_task_wdt.h>
#include "page.h"
#include "claude_icon.h"
#include "weather.h"
#include "radar.h"
#include "news.h"
#include "claude.h"
#include "agenda.h"
#include "sessions.h"
#include "football.h"
#include "callscreen.h"
#include "focus.h"
#include "dark.h"
#include "button.h"
#include "splash.h"
#include "screenshot.h"
#include "panel.h"

#if LV_MEM_CUSTOM != 1
#error "Build with the project's libraries/lv_conf.h (use: make build)"
#endif

using config::HOSTNAME;
using config::ROTATE_SECONDS;
#define LVGL_TICK_MS 2

HWCDC USBSerial;
WebServer server(80);

// ---------- Display (pins/timings from Waveshare's V4 examples) ----------
Arduino_DataBus *bus = new Arduino_SWSPI(GFX_NOT_DEFINED, 42, 2, 1, GFX_NOT_DEFINED);
Arduino_ESP32RGBPanel *rgbpanel = new Arduino_ESP32RGBPanel(
  40, 39, 38, 41,
  46, 3, 8, 18, 17,
  14, 13, 12, 11, 10, 9,
  5, 45, 48, 47, 21,
  1, 10, 8, 50,
  1, 10, 8, 20);
Arduino_RGB_Display *gfx = new Arduino_RGB_Display(
  480, 480, rgbpanel, 2, true,
  bus, GFX_NOT_DEFINED, st7701_type1_init_operations, sizeof(st7701_type1_init_operations));

// ---------- Touch ----------
TouchDrvGT911 GT911;
bool touchOk = false;
int16_t tx[5], ty[5];
uint32_t lastTouchMs = 0;

uint8_t touchAddr = 0;
// GET /perf: touches seen, and "nothing new" answers during a touch, which the
// vendor driver would have reported as the finger being lifted
uint32_t touchCount = 0, falseLifts = 0;

// Reads the GT911 directly. Its driver treats "no new data yet" as "no finger", and we
// ask faster than the chip measures, so one tap could turn into several. Here a finger
// counts as lifted only when the chip says so (or goes silent for a while).
bool readFinger(int16_t &x, int16_t &y) {
  static bool down = false;
  static int16_t lastX = 0, lastY = 0;
  static uint32_t heardMs = 0;
  uint8_t d[6];
  Wire.beginTransmission(touchAddr);
  Wire.write(0x81); Wire.write(0x4E);            // status, then the first touch point
  bool ok = Wire.endTransmission(false) == 0 && Wire.requestFrom(touchAddr, (uint8_t)6) == 6;
  for (int i = 0; ok && i < 6; i++) d[i] = Wire.read();
  if (ok && (d[0] & 0x80)) {                     // new measurement
    Wire.beginTransmission(touchAddr);           // tell the chip we have it
    Wire.write(0x81); Wire.write(0x4E); Wire.write(0);
    Wire.endTransmission();
    heardMs = millis();
    bool now = (d[0] & 0x0F) > 0;
    if (now) { lastX = d[2] | d[3] << 8; lastY = d[4] | d[5] << 8; }
    if (now && !down) touchCount++;
    down = now;
  } else if (down) {
    falseLifts++;
    if (millis() - heardMs > 150) down = false;  // missed the lift
  }
  x = lastX; y = lastY;
  return down;
}

bool initTouch() {
  Wire.begin(15, 7);
  delay(100);
  uint8_t addr = 0;
  for (uint8_t a : {GT911_SLAVE_ADDRESS_L, GT911_SLAVE_ADDRESS_H}) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) { addr = a; break; }
  }
  if (!addr) return false;
  touchAddr = addr;
  GT911.setPins(-1, -1);
  if (!GT911.begin(Wire, addr, 15, 7)) return false;
  GT911.setMaxTouchPoint(1);
  return true;
}

// ---------- LVGL glue ----------
static lv_disp_draw_buf_t drawBuf;

void dispFlush(lv_disp_drv_t *d, const lv_area_t *a, lv_color_t *px) {
  gfx->draw16bitRGBBitmap(a->x1, a->y1, (uint16_t *)&px->full, a->x2 - a->x1 + 1, a->y2 - a->y1 + 1);
  lv_disp_flush_ready(d);
}

// Simulated finger (POST /test/swipe): feeds LVGL a touch from one point to another
struct { bool on = false; int x1, y1, x2, y2; uint32_t start, ms; } simTouch;

// ---- Gestures, decided on the finger's start and end position ----
// (LVGL's own gesture and scroll detection reacted late and sometimes twice.)
enum { G_NONE, G_TAP, G_LEFT, G_RIGHT, G_UP, G_DOWN };
volatile int gKind = G_NONE;     // finished gesture waiting for loop()
int gX = 0, gY = 0;              // where it started
bool gOverlay = false, gDetail = false;   // was a full-screen layer / the article open when it started?

void trackFinger(bool down, int x, int y) {
  static bool was = false;
  static int x0, y0, lx, ly;
  if (down && !was) {
    x0 = lx = x; y0 = ly = y;
    gOverlay = focus::on || dark::on || callscreen::covering() || radar::on || splash::covering();
    gDetail = news::detailOpen();
  } else if (down) { lx = x; ly = y; }
  else if (was) {
    int dx = lx - x0, dy = ly - y0, ax = abs(dx), ay = abs(dy);
    int k = G_NONE;
    if (ay >= 40 && ay * 10 > ax * 12) k = dy < 0 ? G_UP : G_DOWN;
    else if (ax >= 50 && ax * 10 > ay * 12) k = dx < 0 ? G_LEFT : G_RIGHT;
    else if (ax <= 15 && ay <= 15) k = G_TAP;
    gX = x0; gY = y0;
    gKind = k;
  }
  was = down;
}

void touchRead(lv_indev_drv_t *, lv_indev_data_t *data) {
  if (simTouch.on) {
    uint32_t t = millis() - simTouch.start;
    bool down = t < simTouch.ms;
    if (!down) { t = simTouch.ms; simTouch.on = false; }
    data->point.x = simTouch.x1 + (simTouch.x2 - simTouch.x1) * (int)t / (int)simTouch.ms;
    data->point.y = simTouch.y1 + (simTouch.y2 - simTouch.y1) * (int)t / (int)simTouch.ms;
    data->state = down ? LV_INDEV_STATE_PR : LV_INDEV_STATE_REL;
    trackFinger(down, data->point.x, data->point.y);
    lastTouchMs = millis();
    if (!dark::on) dark::touched();   // keep the screen lit while in use
    return;
  }
  if (touchOk && readFinger(tx[0], ty[0])) {
    data->point.x = gfx->width() - tx[0];   // panel rotated 180°
    data->point.y = gfx->height() - ty[0];
    data->state = LV_INDEV_STATE_PR;
    trackFinger(true, data->point.x, data->point.y);
    lastTouchMs = millis();
    if (!dark::on) dark::touched();   // keep the screen lit while in use
  } else {
    data->state = LV_INDEV_STATE_REL;
    trackFinger(false, 0, 0);
  }
}

void lvglTick(void *) { lv_tick_inc(LVGL_TICK_MS); }

// Render timing (GET /perf): LVGL reports each refresh's duration
uint32_t perfFrames = 0, perfTotalMs = 0, perfMaxMs = 0, perfStartMs = 0;
void dispMonitor(lv_disp_drv_t *, uint32_t ms, uint32_t px) {
  perfFrames++; perfTotalMs += ms; if (ms > perfMaxMs) perfMaxMs = ms;
  news::onRendered();
}

// ---------- Pages ----------
// Weather stays first; arrangePages() puts the others in the order of config.h
Page pages[] = {
  { "weather", 0x6CC4FF, "WEATHER",  "",              "--", "" },
  { "claude",  0xF0956A, "CLAUDE",   "Tokens today",  "--", "Waiting for usage data." },
  { "sessions", 0xF0956A, "CLAUDE SESSIONS", "",             "",   "" },
  { "calendar", 0xA78BFA, "CALENDAR", "",             "",   "" },
  { "news",    0xF5C451, "NEWS",     "Headlines",     "",   "News source comes later." },
  { "football", 0x7ED957, "FOOTBALL", "",           "",   "" },
};
const int PAGE_COUNT = sizeof(pages) / sizeof(pages[0]);

lv_obj_t *pager, *tiles[PAGE_COUNT], *lblClock, *lblDate, *lblWifi, *dotsRow, *cityRow, *cityDot[weather::MAX_CITIES], *btnPin, *btnFocus;
bool pinned = false;   // only the current page is shown: no rotation, swipes or page switches
uint32_t bootMs = 0;
const uint32_t LOAD_WAIT_MS = 60000;   // rotate anyway after this long, so a missing source can't hold the screen
const int WEATHER = 0;            // index in pages[]; not part of the rotation
const uint32_t WEATHER_STAY_MS = 45000;   // with one city the weather page closes by itself; several take turns until you close it
int currentPage = 1;
int returnPage = 1, pinnedPage = 1;
uint32_t holdUntil = 0;           // no rotation before this time (a meeting is coming up)
lv_obj_t *btnTemp, *lblTemp;
uint32_t lastSwitchMs = 0;

int pageIndex(const String &id) {
  for (int i = 0; i < PAGE_COUNT; i++) if (pages[i].on && id == pages[i].id) return i;
  return -1;   // unknown, or switched off in config.h
}

// The pages that are off are still built, but never shown or filled
int pagesOn = 0;   // without weather
void arrangePages() {
  pages[WEATHER].on = true;
  int next = WEATHER + 1;
  for (const char *id : config::PAGES) {
    int i = next;
    while (i < PAGE_COUNT && strcmp(pages[i].id, id)) i++;
    if (i == PAGE_COUNT) { events::add("config.h: page \"%s\" is unknown or listed twice", id); continue; }
    std::swap(pages[i], pages[next]);
    pages[next++].on = true;
  }
  if (next == WEATHER + 1) pages[next++].on = true;   // something has to be shown
  pagesOn = next - WEATHER - 1;
}

lv_obj_t *mkLabel(lv_obj_t *parent, const lv_font_t *font, uint32_t color) {
  lv_obj_t *l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  return l;
}

void updateDots() {
  for (int i = 0; i < PAGE_COUNT; i++) {
    bool on = i == currentPage;
    lv_obj_set_size(pages[i].dot, on ? 22 : 6, 6);
    lv_obj_set_style_bg_color(pages[i].dot, lv_color_hex(on ? pages[i].accent : 0x3A4352), 0);
  }
  if (pinned || currentPage == WEATHER || pagesOn < 2) lv_obj_add_flag(dotsRow, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_clear_flag(dotsRow, LV_OBJ_FLAG_HIDDEN);
  // On the weather page: one dot per city
  size_t n = weather::cities.size();
  for (size_t i = 0; i < weather::MAX_CITIES; i++) {
    bool on = i == weather::shown;
    if (i < n) lv_obj_clear_flag(cityDot[i], LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(cityDot[i], LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_size(cityDot[i], on ? 22 : 6, 6);
    lv_obj_set_style_bg_color(cityDot[i], lv_color_hex(on ? pages[WEATHER].accent : 0x3A4352), 0);
  }
  if (pinned || currentPage != WEATHER || n < 2) lv_obj_add_flag(cityRow, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_clear_flag(cityRow, LV_OBJ_FLAG_HIDDEN);
}

// Header button: the temperature; while the weather page is open, a close button
void updateTempButton() {
  if (!btnTemp) return;
  bool open = currentPage == WEATHER;
  static int was = -1;
  if (was != open) {   // only on a change: setting a style redraws the button
    was = open;
    lv_obj_set_style_bg_color(btnTemp, lv_color_hex(open ? pages[WEATHER].accent : theme::CARD_TOP), 0);
    lv_obj_set_style_text_color(lblTemp, lv_color_hex(open ? 0x10141C : theme::TEXT), 0);
  }
  const char *t = open ? LV_SYMBOL_CLOSE : weather::homeText.c_str();
  if (strcmp(t, lv_label_get_text(lblTemp))) lv_label_set_text(lblTemp, t);
}

// ---- page switching: the pages form a ring; both directions slide ----
// Ends a slide at once: only the current page stays visible
void finishSlide() {
  for (int i = 0; i < PAGE_COUNT; i++) {
    lv_anim_del(tiles[i], NULL);
    lv_obj_set_x(tiles[i], 0);
    if (i != currentPage) lv_obj_add_flag(tiles[i], LV_OBJ_FLAG_HIDDEN); else lv_obj_clear_flag(tiles[i], LV_OBJ_FLAG_HIDDEN);
  }
}

void slideX(void *o, int32_t v) { lv_obj_set_x((lv_obj_t *)o, v); }

// dir: +1 the new page comes in from the right, -1 from the left
void showPage(int i, int dir = 1, bool anim = true) {
  finishSlide();   // settle an earlier slide first
  if (i == currentPage) return;
  radar::close();
  int from = currentPage;
  if (i == WEATHER) { returnPage = from; weather::select(0); }   // opens with the home city
  currentPage = i;
  lastSwitchMs = millis();
  updateDots();
  updateTempButton();
  if (strcmp(pages[i].id, "news") == 0) news::top();   // show the newest first, also when swiped or rotated round to it
  if (strcmp(pages[i].id, "football") == 0) football::top();
  if (!anim) { finishSlide(); return; }
  lv_obj_set_x(tiles[i], dir * 480);
  lv_obj_clear_flag(tiles[i], LV_OBJ_FLAG_HIDDEN);
  for (int k = 0; k < 2; k++) {
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, tiles[k ? i : from]);
    lv_anim_set_values(&a, k ? dir * 480 : 0, k ? 0 : -dir * 480);
    lv_anim_set_time(&a, 280);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_set_exec_cb(&a, slideX);
    if (k) lv_anim_set_ready_cb(&a, [](lv_anim_t *) { finishSlide(); });
    lv_anim_start(&a);
  }
}

void setPinned(bool on);

void closeWeather() {
  if (currentPage != WEATHER) return;
  if (pinned && pinnedPage == WEATHER) setPinned(false);   // closing a pinned weather page unpins it
  showPage(returnPage, -1);
}

// Next / previous city on the weather page
void stepCity(int d) {
  weather::step(d);
  lastSwitchMs = millis();
  updateDots();
}

// Next / previous page (weather is not one of them). byItself: the rotation, which leaves out
// football when nobody plays
void goPage(int d, bool byItself = false) {
  if (currentPage == WEATHER) { closeWeather(); return; }
  int i = currentPage;
  do { i = (i + d + PAGE_COUNT) % PAGE_COUNT; } while (i != currentPage && (i == WEATHER || !pages[i].on || (byItself && !strcmp(pages[i].id, "football") && !football::inRotation())));
  showPage(i, d);
}

// Runs in loop(): acts on the gesture the touch handler found
void handleGesture() {
  int k = gKind;
  if (k == G_NONE) return;
  gKind = G_NONE;
  if (gOverlay || radar::on) return;              // focus, dark and call screens take no gestures
  if (gDetail) {                                  // article open when the finger went down
    if (k == G_UP) news::detailFlip(1);
    else if (k == G_DOWN) news::detailFlip(-1);
    else if (k == G_TAP && news::detailTextHit(gX, gY)) news::detailFlip(1);
    return;
  }
  if (currentPage == WEATHER && !news::detailOpen()) {   // sideways: the next city; a tap leaves the page
    if (gY >= 70 && weather::cities.size() > 1 && (k == G_LEFT || k == G_RIGHT)) { if (!pinned) stepCity(k == G_LEFT ? 1 : -1); return; }
    if (gY >= 70 && (k == G_TAP || k == G_LEFT || k == G_RIGHT) && !(pinned && pinnedPage == WEATHER)) closeWeather();
    return;
  }
  if (pinned || news::detailOpen() || gY < 70 || gY > 445) return;   // header and dots take none
  if (k == G_LEFT) goPage(1);                     // swipe left: next page
  else if (k == G_RIGHT) goPage(-1);              // swipe right: previous page
}

// ---- header buttons: pin and focus ----
void drawPinIcon(lv_event_t *e) {
  lv_area_t a;
  lv_obj_get_coords(lv_event_get_target(e), &a);
  lv_coord_t x = (a.x1 + a.x2) / 2, y = (a.y1 + a.y2) / 2;
  lv_draw_rect_dsc_t d;
  lv_draw_rect_dsc_init(&d);
  d.bg_color = lv_color_hex(pinned ? 0x10141C : theme::MUTED);
  lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
  auto box = [&](int x1, int y1, int x2, int y2, int radius) {
    lv_area_t r = { (lv_coord_t)(x + x1), (lv_coord_t)(y + y1), (lv_coord_t)(x + x2), (lv_coord_t)(y + y2) };
    d.radius = radius;
    lv_draw_rect(ctx, &d, &r);
  };
  box(-7, -13, 7, -10, 2);     // cap
  lv_point_t body[] = { { (lv_coord_t)(x - 4), (lv_coord_t)(y - 10) }, { (lv_coord_t)(x + 4), (lv_coord_t)(y - 10) },
                        { (lv_coord_t)(x + 7), (lv_coord_t)(y + 1) }, { (lv_coord_t)(x - 7), (lv_coord_t)(y + 1) } };
  d.radius = 0;
  lv_draw_polygon(ctx, &d, body, 4);
  box(-10, 0, 10, 3, 2);       // plate
  box(-1, 3, 1, 13, 1);        // needle
}

void setPinned(bool on) {
  pinned = on;
  if (on) pinnedPage = currentPage;
  lastSwitchMs = millis();
  lv_obj_set_style_bg_color(btnPin, lv_color_hex(on ? theme::WARN : theme::CARD_TOP), 0);
  lv_obj_invalidate(btnPin);
  if (on) {
    finishSlide();   // settle a slide in progress
  }
  updateDots();

}

void setFocus(bool on) {
  focus::set(on);
  if (callscreen::covering()) lv_obj_move_foreground(callscreen::root);
  else if (callscreen::active()) callscreen::placePill(on);
  lastSwitchMs = millis();
}

lv_obj_t *headerButton(int right, lv_event_cb_t onClick) {
  lv_obj_t *b = lv_obj_create(lv_scr_act());
  lv_obj_remove_style_all(b);
  lv_obj_set_size(b, 54, 50);
  lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -right, 12);
  lv_obj_set_ext_click_area(b, 4);   // together with the size: about 62 x 58 px to hit
  lv_obj_set_style_radius(b, 14, 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(theme::CARD_TOP), 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(0x3A475C), LV_STATE_PRESSED);
  lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(b, onClick, LV_EVENT_CLICKED, NULL);
  return b;
}

void buildHeaderButtons() {
  btnTemp = headerButton(194, [](lv_event_t *) {
    if (currentPage == WEATHER) closeWeather(); else showPage(WEATHER, 1);
  });
  lblTemp = mkLabel(btnTemp, &lv_font_montserrat_26, theme::TEXT);
  lv_label_set_text(lblTemp, "--\xC2\xB0");
  lv_obj_center(lblTemp);

  btnPin = headerButton(134, [](lv_event_t *) { setPinned(!pinned); });
  lv_obj_t *pin = lv_obj_create(btnPin);
  lv_obj_remove_style_all(pin);
  lv_obj_set_size(pin, 28, 30);
  lv_obj_center(pin);
  lv_obj_clear_flag(pin, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(pin, drawPinIcon, LV_EVENT_DRAW_MAIN, NULL);

  btnFocus = headerButton(72, [](lv_event_t *) { setFocus(true); });
  // Crescent moon: a disc with a bite in the button's color
  const int spec[2][4] = { { 24, 0, 0, 0 }, { 21, 7, -5, 1 } };   // size, x, y, is bite
  for (auto &m : spec) {
    lv_obj_t *o = lv_obj_create(btnFocus);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, m[0], m[0]);
    lv_obj_align(o, LV_ALIGN_CENTER, m[1], m[2]);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(m[3] ? theme::CARD_TOP : theme::MUTED), 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
  }
  focus::build([](lv_event_t *) { setFocus(false); });
}

// Vertical positions inside a card (content area is 392 x 300)
void layoutText(Page &p) {
  bool hasValue = lv_label_get_text(p.lblValue)[0];
  lv_obj_align(p.lblText, LV_ALIGN_TOP_LEFT, 0, hasValue ? 136 : 76);
}

lv_obj_t *buildPage(Page &p, lv_obj_t *tile) {
  lv_obj_t *card = lv_obj_create(tile);
  lv_obj_set_size(card, 440, 348);
  lv_obj_center(card);
  lv_obj_set_style_radius(card, 28, 0);
  lv_obj_set_style_bg_color(card, lv_color_hex(theme::CARD_TOP), 0);
  lv_obj_set_style_border_width(card, 1, 0);
  lv_obj_set_style_border_color(card, lv_color_hex(0xFFFFFF), 0);
  lv_obj_set_style_border_opa(card, LV_OPA_10, 0);
  lv_obj_set_style_pad_all(card, 24, 0);
  lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(card, LV_OBJ_FLAG_CLICKABLE);   // touches go to what is on the card

  // Eyebrow: accent dot + uppercase label
  lv_obj_t *dot = lv_obj_create(card);
  lv_obj_remove_style_all(dot);
  lv_obj_set_size(dot, 8, 8);
  lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(dot, lv_color_hex(p.accent), 0);
  lv_obj_align(dot, LV_ALIGN_TOP_LEFT, 0, 4);

  p.lblEyebrow = mkLabel(card, &lv_font_montserrat_14, p.accent);
  lv_obj_set_style_text_letter_space(p.lblEyebrow, 2, 0);
  lv_obj_align(p.lblEyebrow, LV_ALIGN_TOP_LEFT, 16, 0);
  lv_label_set_text(p.lblEyebrow, p.eyebrow);
  if (!strcmp(p.id, "claude") || !strcmp(p.id, "sessions")) {   // Claude's starburst instead of the dot
    lv_obj_add_flag(dot, LV_OBJ_FLAG_HIDDEN);
    lv_obj_align(claudeIcon(card, p.accent), LV_ALIGN_TOP_LEFT, -2, -2);
    lv_obj_set_x(p.lblEyebrow, 25);
  }

  p.lblUpdated = mkLabel(card, &lv_font_montserrat_12, theme::FAINT);
  lv_obj_align(p.lblUpdated, LV_ALIGN_TOP_RIGHT, 0, 1);
  lv_label_set_text(p.lblUpdated, "");

  p.lblTitle = mkLabel(card, &lv_font_montserrat_26, theme::TEXT);
  lv_obj_set_width(p.lblTitle, 392);
  lv_label_set_long_mode(p.lblTitle, LV_LABEL_LONG_DOT);
  lv_obj_align(p.lblTitle, LV_ALIGN_TOP_LEFT, 0, 30);
  lv_label_set_text(p.lblTitle, p.title);

  p.lblValue = mkLabel(card, &lv_font_montserrat_48, theme::TEXT);
  lv_obj_set_width(p.lblValue, 392);
  lv_label_set_long_mode(p.lblValue, LV_LABEL_LONG_DOT);
  lv_obj_align(p.lblValue, LV_ALIGN_TOP_LEFT, 0, 72);
  lv_label_set_text(p.lblValue, p.value);

  p.lblText = mkLabel(card, &lv_font_montserrat_20, theme::MUTED);
  lv_obj_set_width(p.lblText, 392);
  lv_label_set_long_mode(p.lblText, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_line_space(p.lblText, 6, 0);
  lv_label_set_text(p.lblText, p.text);
  layoutText(p);
  return card;
}

void buildUi() {
  lv_obj_t *scr = lv_scr_act();
  lv_obj_set_style_bg_color(scr, lv_color_hex(theme::BG_TOP), 0);
  lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

  lblClock = mkLabel(scr, &lv_font_montserrat_30, theme::TEXT);
  lv_obj_align(lblClock, LV_ALIGN_TOP_LEFT, 28, 16);
  lv_label_set_text(lblClock, "--:--");

  lblDate = mkLabel(scr, &lv_font_montserrat_14, theme::MUTED);
  lv_obj_align(lblDate, LV_ALIGN_TOP_LEFT, 29, 52);
  lv_label_set_text(lblDate, "");

  lblWifi = mkLabel(scr, &lv_font_montserrat_20, theme::WARN);
  lv_obj_align(lblWifi, LV_ALIGN_TOP_RIGHT, -28, 22);
  lv_label_set_text(lblWifi, LV_SYMBOL_WIFI);

  buildHeaderButtons();

  pager = lv_obj_create(scr);   // the pages sit on top of each other; only the current one is visible
  lv_obj_remove_style_all(pager);
  lv_obj_set_size(pager, 480, 360);
  lv_obj_align(pager, LV_ALIGN_TOP_MID, 0, 80);
  lv_obj_clear_flag(pager, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(pager, LV_OBJ_FLAG_CLICKABLE);

  lv_obj_t *dots = dotsRow = lv_obj_create(scr);
  lv_obj_remove_style_all(dots);
  lv_obj_set_size(dots, 200, 10);
  lv_obj_align(dots, LV_ALIGN_BOTTOM_MID, 0, -18);
  lv_obj_set_flex_flow(dots, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(dots, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(dots, 6, 0);

  cityRow = lv_obj_create(scr);
  lv_obj_remove_style_all(cityRow);
  lv_obj_set_size(cityRow, 200, 10);
  lv_obj_align(cityRow, LV_ALIGN_BOTTOM_MID, 0, -18);
  lv_obj_set_flex_flow(cityRow, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(cityRow, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(cityRow, 6, 0);
  for (lv_obj_t *&d : cityDot) {
    d = lv_obj_create(cityRow);
    lv_obj_remove_style_all(d);
    lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(d, 3, 0);
  }

  for (int i = 0; i < PAGE_COUNT; i++) {
    lv_obj_t *tile = tiles[i] = lv_obj_create(pager);
    lv_obj_remove_style_all(tile);
    lv_obj_set_size(tile, 480, 360);
    lv_obj_clear_flag(tile, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(tile, LV_OBJ_FLAG_CLICKABLE);
    if (i != currentPage) lv_obj_add_flag(tile, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *card = buildPage(pages[i], tile);
    if (strcmp(pages[i].id, "weather") == 0) weather::build(pages[i], card);
    if (strcmp(pages[i].id, "news") == 0) news::build(pages[i], card);
    if (strcmp(pages[i].id, "claude") == 0) claude::build(pages[i], card);
    if (strcmp(pages[i].id, "calendar") == 0) agenda::build(pages[i], card);
    if (strcmp(pages[i].id, "sessions") == 0) sessions::build(pages[i], card);
    if (strcmp(pages[i].id, "football") == 0) football::build(pages[i], card);
    lv_obj_t *d = lv_obj_create(dots);
    lv_obj_remove_style_all(d);
    lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(d, 3, 0);
    pages[i].dot = d;
    if (i == WEATHER || !pages[i].on) lv_obj_add_flag(d, LV_OBJ_FLAG_HIDDEN);
  }
  updateDots();
  radar::build();
}

void showWifi(bool up) {
  lv_obj_set_style_text_color(lblWifi, lv_color_hex(up ? theme::GOOD : theme::WARN), 0);
}

void setLabel(lv_obj_t *l, const char *t) { if (strcmp(lv_label_get_text(l), t)) lv_label_set_text(l, t); }   // only redraw what changed

bool firstDataLoaded() {   // of what is set up in config.h
  return weather::page && (weather::noCity() || weather::page->updatedMs) && (!news::wanted || !news::NFEEDS || (news::page && news::page->updatedMs));
}

void tickUi() {
  static uint32_t last = 0;
  if (millis() - last < 1000) return;
  last = millis();

  struct tm t;
  if (localNow(&t)) {
    char buf[40];
    snprintf(buf, sizeof buf, "%02d:%02d", t.tm_hour, t.tm_min);
    setLabel(lblClock, buf);
    strftime(buf, sizeof buf, "%a, %d.%m.", &t);   // Tue, 22.12.
    setLabel(lblDate, buf);
  }

  for (auto &p : pages) {
    if (!p.updatedMs) continue;
    uint32_t s = (millis() - p.updatedMs) / 1000;
    char age[24] = "just now";
    if (s >= 3600) snprintf(age, sizeof age, "%lu h ago", s / 3600);
    else if (s >= 60) snprintf(age, sizeof age, "%lu min ago", s / 60);
    setLabel(p.lblUpdated, age);
  }

  updateTempButton();
  if (currentPage == WEATHER && (weather::cities.size() < 2 || pinned) && !radar::on && !(pinned && pinnedPage == WEATHER) && !focus::on && millis() - lastSwitchMs > WEATHER_STAY_MS &&
      (!lastTouchMs || millis() - lastTouchMs > WEATHER_STAY_MS)) closeWeather();

  // Wait for the first weather and news (at most LOAD_WAIT_MS), so no page rotates in half-empty
  bool loaded = firstDataLoaded();
  bool ready = loaded || millis() - bootMs > LOAD_WAIT_MS;
  static bool wasReady = false;
  if (ready && !wasReady) { wasReady = true; lastSwitchMs = millis(); }   // the first page gets its full time once everything is there
  bool touchedRecently = lastTouchMs && millis() - lastTouchMs < config::PAUSE_AFTER_TOUCH_SECONDS * 1000UL;
  if (!touchedRecently && !news::detailOpen() && !callscreen::covering() && ready && !(holdUntil && (int32_t)(millis() - holdUntil) < 0) && currentPage != WEATHER && !pinned && !focus::on && !dark::on && millis() - lastSwitchMs > ROTATE_SECONDS * 1000UL) {
    goPage(1, true);
  }
  if (currentPage == WEATHER && weather::cities.size() > 1 && !radar::on && !touchedRecently && !callscreen::covering() && !pinned && !focus::on && !dark::on &&
      millis() - lastSwitchMs > ROTATE_SECONDS * 1000UL) stepCity(1);
  static uint32_t cityVersion = 0;
  if (cityVersion != weather::version) { cityVersion = weather::version; updateDots(); }   // a city was added or removed
}

// ---------- HTTP ----------
void sendJson(int code, JsonDocument &doc) {
  String out;
  serializeJson(doc, out);
  server.send(code, "application/json", out);
}

void handleStatus() {
  JsonDocument doc;
  doc["name"] = HOSTNAME;
  doc["ip"] = WiFi.localIP().toString();
  doc["rssi"] = WiFi.RSSI();
  doc["uptime_s"] = millis() / 1000;
  doc["free_heap"] = ESP.getFreeHeap();
  doc["free_psram"] = ESP.getFreePsram();
  doc["page"] = pages[currentPage].id;
  doc["loaded"] = firstDataLoaded();
  doc["pinned"] = pinned;
  doc["focus"] = focus::on;
  doc["dark"] = dark::on;
  doc["dark_reason"] = dark::reason;
  doc["button_presses"] = button::presses;
  doc["night"] = dark::nightText();
  doc["mac_seen_s"] = (millis() - dark::macSeenMs) / 1000;
  doc["backlight_ok"] = dark::lightOk;
  doc["panel_powered"] = displaychip::powered();   // read from the display chip
  doc["light"] = displaychip::lightPercent();
  doc["weather"] = weather::status;
  doc["ntfy"] = notify::lastStatus;
  doc["call"] = callscreen::NAMES[callscreen::state];
  doc["call_hidden"] = callscreen::hidden;
  news::statusJson(doc["news"].to<JsonObject>());
  JsonArray arr = doc["pages"].to<JsonArray>();
  for (auto &p : pages) if (p.on) arr.add(p.id);
  sendJson(200, doc);
}

// POST /widget/<id>  {"title":..., "value":..., "text":..., "show":true}
void handleWidget(const String &id) {
  int i = pageIndex(id);
  if (i < 0) { server.send(404, "application/json", "{\"error\":\"unknown widget\"}"); return; }
  Page &p = pages[i];
  if (!strcmp(p.id, "news")) { server.send(400, "application/json", "{\"error\":\"news is filled from RSS feeds\"}"); return; }

  String body = server.arg("plain");
  JsonDocument doc;
  bool show = true, parsed;
  if (server.method() == HTTP_GET) {   // browser-friendly: ?title=..&value=..&text=..
    for (const char *k : {"title", "value", "text"}) if (server.hasArg(k)) doc[k] = server.arg(k);
    parsed = doc.size() > 0;
    if (!parsed) { server.send(400, "application/json", "{\"error\":\"add ?title=..&text=.. or POST JSON\"}"); return; }
  } else {
    parsed = deserializeJson(doc, body) == DeserializationError::Ok && doc.is<JsonObject>();
  }
  if (parsed) {
    if (doc["title"].is<const char *>()) lv_label_set_text(p.lblTitle, doc["title"]);
    if (doc["value"].is<const char *>()) {
      const char *v = doc["value"];
      lv_label_set_text(p.lblValue, v);
      layoutText(p);
    }
    if (doc["text"].is<const char *>()) lv_label_set_text(p.lblText, doc["text"]);
    show = doc["show"] | true;
  } else {
    lv_label_set_text(p.lblText, body.c_str());   // plain text body
  }
  p.updatedMs = millis();
  lv_label_set_text(p.lblUpdated, "just now");
  if (show && !pinned) { showPage(i, i >= currentPage ? 1 : -1); lastTouchMs = 0; }   // pinned: update quietly
  USBSerial.printf("Push -> %s\n", p.id);
  server.send(200, "application/json", "{\"ok\":true}");
}

void handleRoute() {
  String uri = server.uri();
  if (uri.startsWith("/widget/")) return handleWidget(uri.substring(8));   // GET or POST
  if (server.method() == HTTP_POST && uri.startsWith("/show/")) {
    int i = pageIndex(uri.substring(6));
    if (i < 0) { server.send(404, "application/json", "{\"error\":\"unknown widget\"}"); return; }
    if (pinned && i != currentPage) { server.send(409, "application/json", "{\"error\":\"another page is pinned\"}"); return; }
    showPage(i, i >= currentPage ? 1 : -1); lastTouchMs = 0;
    server.send(200, "application/json", "{\"ok\":true}");
    return;
  }
  server.send(404, "application/json", "{\"error\":\"not found\"}");
}

// Remembers what the main loop was doing whenever a step took too long (GET /perf)
struct Stall { const char *step; uint32_t atMs, tookMs; };
Stall stalls[12];
int stallCount = 0;

void startServer() {
  server.on("/", HTTP_GET, handleStatus);
  // POST /call?state=live|muted|incall|off&cam=0|1&share=0|1&secs=N (sent by the Mac agent, repeated as a heartbeat)
  server.on("/call", HTTP_POST, [] {
    bool ok = callscreen::setByName(server.arg("state"),
      server.hasArg("cam") ? server.arg("cam").toInt() : -1, server.arg("share") == "1",
      server.hasArg("secs") ? server.arg("secs").toInt() : -1);
    server.send(ok ? 200 : 400, "application/json", ok ? "{\"ok\":true}" : "{\"error\":\"state must be live, muted, incall or off\"}");
  });
  // The Mac says its display is on (every few seconds)
  server.on("/mac", HTTP_POST, [] { dark::macSeen(); server.send(200, "application/json", "{\"ok\":true}"); });
  // POST /night?from=hh:mm&to=hh:mm (saved; same time twice = no night hours)
  server.on("/night", HTTP_POST, [] {
    bool ok = dark::setNight(dark::parseTime(server.arg("from")), dark::parseTime(server.arg("to")));
    server.send(ok ? 200 : 400, "application/json", ok ? "{\"ok\":true,\"night\":\"" + dark::nightText() + "\"}" : String("{\"error\":\"use from=hh:mm&to=hh:mm\"}"));
  });
  // POST /light?percent=100 (saved): brightness, 5-100
  server.on("/light", HTTP_POST, [] {
    bool ok = dark::setLevel(server.arg("percent").toInt());
    server.send(ok ? 200 : 400, "application/json", ok ? "{\"ok\":true}" : "{\"error\":\"percent must be 5 to 100\"}");
  });
  // For testing without waiting: Mac gone now, and/or seconds a tap keeps the screen lit
  server.on("/test/dark", HTTP_POST, [] {
    if (server.arg("macaway") == "1") dark::macAway = true;
    if (server.hasArg("wake")) dark::wakeMs = server.arg("wake").toInt() * 1000UL;
    if (server.arg("forget") == "1") dark::woken = false;
    server.send(200, "application/json", "{\"ok\":true}");
  });
  // Acts like the power button held for that long (3000 or more turns the device off)
  server.on("/test/button", HTTP_POST, [] {
    int ms = server.arg("ms").toInt();
    if (ms > 0) button::simUntil = millis() + ms;
    server.send(ms > 0 ? 200 : 400, "application/json", ms > 0 ? "{\"ok\":true}" : "{\"error\":\"use ms=100\"}");
  });
  // POST /test/splash?show=welcome|goodbye|sleep|hold keeps that picture for 10 s; ?play=welcome runs it
  server.on("/test/splash", HTTP_POST, [] {
    String s = server.arg("show");
    server.send(200, "application/json", "{\"ok\":true}");
    if (server.arg("play") == "welcome") splash::welcome(dark::level);
    else if (s == "hold") { splash::holding(0.6f); splash::testing = true; splash::testMs = millis(); }
    else if (s.length()) splash::test(s == "sleep" ? "Sleeping" : s == "goodbye" ? "Goodbye" : "Welcome", s == "sleep");
  });
  // Same as the header buttons: POST /pin?on=1|0 and /focus?on=1|0
  server.on("/pin", HTTP_POST, [] { setPinned(server.arg("on") == "1"); server.send(200, "application/json", "{\"ok\":true}"); });
  server.on("/focus", HTTP_POST, [] { setFocus(server.arg("on") == "1"); server.send(200, "application/json", "{\"ok\":true}"); });
  server.on("/events", HTTP_GET, [] { JsonDocument d; events::json(d.to<JsonArray>()); sendJson(200, d); });
  // Freezes the main loop on purpose, to check that the watchdog restarts the board
  server.on("/test/freeze", HTTP_POST, [] { server.send(200, "application/json", "{\"ok\":true}"); delay(100); events::add("test: freezing on purpose"); for (;;) {} });
  // From the Mac: POST /claude?used=123.45&limit=500&resets=2027-01-01, or ?error=...
  server.on("/claude", HTTP_POST, [] {
    bool ok = claude::update(server.arg("used"), server.arg("limit"), server.arg("resets"), server.arg("today"), server.arg("since"), server.arg("age").toInt(), server.arg("error"), server.arg("pop") == "1");
    server.send(ok ? 200 : 400, "application/json", ok ? "{\"ok\":true}" : "{\"error\":\"need used, limit (and resets) or error\"}");
  });
  // Plays the spending animation again: POST /test/claude?add=3.20; &pop=1 brings the page up, &at=1500 stops at that moment
  server.on("/test/claude", HTTP_POST, [] {
    bool ok = claude::test(server.arg("add").toFloat(), server.hasArg("at") ? server.arg("at").toInt() : -1);
    if (ok && server.arg("pop") == "1") claude::popMs = millis() | 1;
    server.send(ok ? 200 : 400, "application/json", ok ? "{\"ok\":true}" : "{\"error\":\"use add=3.20, not more than was used\"}");
  });
  server.on("/test/claude", HTTP_GET, [] {   // how smoothly the last one played
    JsonDocument d;
    d["playing"] = claude::rollMs != 0; d["frames"] = claude::frames; d["longest_ms"] = claude::longest;
    sendJson(200, d);
  });
  // Claude chats from the Mac (JSON body), see mac/actions/sessions.py
  server.on("/sessions", HTTP_POST, [] {
    bool ok = sessions::update(server.arg("plain"));
    server.send(ok ? 200 : 400, "application/json", ok ? "{\"ok\":true}" : "{\"error\":\"need items\"}");
  });
  server.on("/sessions", HTTP_GET, [] { JsonDocument d; sessions::json(d.to<JsonObject>()); sendJson(200, d); });
  // Today's meetings from the Mac (JSON body)
  server.on("/agenda", HTTP_POST, [] {
    bool ok = agenda::update(server.arg("plain"));
    server.send(ok ? 200 : 400, "application/json", ok ? "{\"ok\":true}" : "{\"error\":\"need date and events, or error\"}");
  });
  server.on("/screenshot.bmp", HTTP_GET, [] { screenshot::send(server, gfx); });
  // POST /weather/radar?open=1|0: the button on the weather page
  server.on("/weather/radar", HTTP_POST, [] {
    if (server.arg("open") == "1") { showPage(WEATHER, 1, false); if (!weather::noCity()) radar::open(); } else radar::close();
    server.send(200, "application/json", "{\"ok\":true}");
  });
  server.on("/weather/radar", HTTP_GET, [] { JsonDocument d; radar::statusJson(d.to<JsonObject>()); sendJson(200, d); });
  // Football: GET shows the state, POST ?view=0.. opens that view (three per league)
  // POST /test/football?at=<unix time>: match days as if it were then; without it the real time again
  server.on("/test/football", HTTP_POST, [] { football::testNow = strtoul(server.arg("at").c_str(), nullptr, 10); server.send(200, "application/json", "{\"ok\":true}"); });
  server.on("/football", HTTP_GET, [] { JsonDocument d; football::statusJson(d.to<JsonObject>()); sendJson(200, d); });
  server.on("/football", HTTP_POST, [] {
    int i = pageIndex("football"), v = server.arg("view").toInt();
    if (i < 0) { server.send(404, "application/json", "{\"error\":\"the football page is off\"}"); return; }
    if (v < 0 || v >= football::VIEWS) { server.send(400, "application/json", "{\"error\":\"no such view\"}"); return; }
    showPage(i, 1, false);
    football::setView(v);
    server.send(200, "application/json", "{\"ok\":true}");
  });
  // Shows another kind of weather until the next refresh: POST /test/weather?code=63&day=1
  server.on("/test/weather", HTTP_POST, [] {
    weather::City &c = weather::cities[weather::shown];
    c.code = server.arg("code").toInt(); c.day = server.arg("day") != "0";
    weather::render();
    server.send(200, "application/json", "{\"ok\":true}");
  });
  // Weather cities, see weather.h
  server.on("/weather", HTTP_GET, [] { JsonDocument d; weather::citiesJson(d.to<JsonObject>()); sendJson(200, d); });
  auto cityReply = [](bool ok, const String &error) {
    JsonDocument d;
    d["ok"] = ok;
    if (ok) weather::citiesJson(d.as<JsonObject>()); else d["error"] = error;
    sendJson(ok ? 200 : 400, d);
  };
  server.on("/weather", HTTP_POST, [cityReply] { String e; bool ok = weather::add(server.arg("name"), server.arg("lat"), server.arg("lon"), e); cityReply(ok, e); });
  server.on("/weather", HTTP_DELETE, [cityReply] { String e; bool ok = weather::removeCity(server.arg("name"), e); cityReply(ok, e); });
  server.on("/news", HTTP_GET, [] { JsonDocument d; news::statusJson(d.to<JsonObject>()); sendJson(200, d); });
  server.on("/news/clicks", HTTP_GET, [] { JsonDocument d; news::clicksJson(d.to<JsonArray>()); sendJson(200, d); });
  server.on("/news/open", HTTP_POST, [] {
    bool ok = news::openSlot(server.arg("slot").toInt());
    server.send(ok ? 200 : 400, "application/json", ok ? "{\"ok\":true}" : "{\"error\":\"no headline in that slot\"}");
  });
  server.on("/news/send", HTTP_POST, [] {
    bool ok = news::sendSlot(server.arg("slot").toInt());
    server.send(ok ? 200 : 400, "application/json", ok ? "{\"ok\":true}" : "{\"error\":\"no headline in that slot\"}");
  });
  // Hide / bring back an article by link (sent articles are hidden automatically)
  server.on("/news/hide", HTTP_POST, [] {
    bool ok = server.arg("link").length() && news::hideArticle(news::keyOf(server.arg("link").c_str(), ""));
    server.send(ok ? 200 : 400, "application/json", ok ? "{\"ok\":true}" : "{\"error\":\"missing link or could not save\"}");
  });
  server.on("/news/unhide", HTTP_POST, [] {   // returns to the list at the next refresh
    bool ok = server.arg("link").length() && news::setHidden(news::keyOf(server.arg("link").c_str(), ""), false);
    server.send(ok ? 200 : 400, "application/json", ok ? "{\"ok\":true}" : "{\"error\":\"missing link or could not save\"}");
  });
  // The daily summary: written by the Mac from /news/digest, see mac/actions/brief.py
  server.on("/news/digest", HTTP_GET, [] { JsonDocument d; news::digestJson(d.to<JsonObject>(), (time_t)server.arg("since").toInt()); sendJson(200, d); });
  server.on("/news/short", HTTP_GET, [] { JsonDocument d; news::shortJson(d.to<JsonObject>()); sendJson(200, d); });
  server.on("/news/text", HTTP_POST, [] {
    bool ok = news::setText(server.arg("plain"));
    server.send(ok ? 200 : 400, "application/json", ok ? "{\"ok\":true}" : "{\"error\":\"unknown link or no text\"}");
  });
  server.on("/news/brief", HTTP_GET, [] { JsonDocument d; news::briefJson(d.to<JsonObject>()); sendJson(200, d); });
  server.on("/news/brief", HTTP_POST, [] {
    bool ok = news::setBrief(server.arg("plain"));
    server.send(ok ? 200 : 400, "application/json", ok ? "{\"ok\":true}" : "{\"error\":\"need date and points\"}");
  });
  server.on("/news/brief/unread", HTTP_POST, [] { news::setBriefRead(false); server.send(200, "application/json", "{\"ok\":true}"); });
  server.on("/news/close", HTTP_POST, [] { news::closeDetail(); server.send(200, "application/json", "{\"ok\":true}"); });
  server.on("/perf", HTTP_GET, [] {
    JsonDocument d;
    uint32_t span = millis() - perfStartMs;
    d["frames"] = perfFrames;
    d["fps"] = span ? perfFrames * 1000.0 / span : 0;
    d["avg_render_ms"] = perfFrames ? (float)perfTotalMs / perfFrames : 0;
    d["max_render_ms"] = perfMaxMs;
    d["uptime_ms"] = millis();
    d["splash_worst_ms"] = splash::worstMs;
    d["panel_guard"] = panel::active;
    d["panel_frames"] = panel::frames;
    d["panel_repaired"] = panel::repaired;   // times the picture would have shifted or skipped
    d["panel_pos"] = panel::sawPos;
    d["panel_turns"] = panel::sawTurns;
    d["wifi_sleep"] = WiFi.getSleep() != WIFI_PS_NONE;
    d["rssi"] = WiFi.RSSI();
    d["touches"] = touchCount;
    d["false_lifts_ignored"] = falseLifts;
    d["largest_block"] = ESP.getMaxAllocHeap();   // HTTPS needs roughly 33 KB in one piece
    JsonArray st = d["stalls"].to<JsonArray>();
    for (int i = max(0, stallCount - 12); i < stallCount; i++) {
      Stall &x = stalls[i % 12];
      st.add(String(x.step) + " " + x.tookMs + " ms at " + x.atMs);
    }
    sendJson(200, d);
    if (server.hasArg("wifisleep")) WiFi.setSleep(server.arg("wifisleep") == "1");   // for comparing response times
    perfFrames = perfTotalMs = perfMaxMs = 0; perfStartMs = millis();
  });
  server.on("/test/shift", HTTP_POST, [] { panel::testShift(); server.send(200, "application/json", "{\"ok\":true}"); });
  // Drops Wi-Fi on purpose, to check that the board comes back by itself
  server.on("/test/wifidrop", HTTP_POST, [] { server.send(200, "application/json", "{\"ok\":true}"); delay(200); WiFi.disconnect(); });
  // e.g. /test/swipe?x1=240&y1=350&x2=240&y2=150&ms=250 (same start and end = tap)
  server.on("/test/swipe", HTTP_POST, [] {
    simTouch.x1 = server.arg("x1").toInt(); simTouch.y1 = server.arg("y1").toInt();
    simTouch.x2 = server.arg("x2").toInt(); simTouch.y2 = server.arg("y2").toInt();
    simTouch.ms = constrain(server.arg("ms").toInt(), 50, 3000);
    simTouch.start = millis(); simTouch.on = true;
    server.send(200, "application/json", "{\"ok\":true}");
  });
  server.on("/news/scrolltest", HTTP_POST, [] { news::scrollTest(); server.send(200, "application/json", "{\"ok\":true}"); });
  server.on("/news/refresh", HTTP_POST, [] { news::refresh(); server.send(200, "application/json", "{\"ok\":true}"); });
  server.onNotFound(handleRoute);
  server.begin();
  if (MDNS.begin(HOSTNAME)) MDNS.addService("http", "tcp", 80);
  configTzTime(config::TIMEZONE, "pool.ntp.org", "time.google.com");
}

// ---------- Setup / loop ----------
void setup() {
  // Send allocations of 256+ bytes (feed text, JSON, strings) to PSRAM so the
  // internal RAM stays in big contiguous blocks for TLS (mbedTLS is internal-only).
  heap_caps_malloc_extmem_enable(256);
  USBSerial.begin(115200);
  setenv("TZ", config::TIMEZONE, 1);   // the clock survives being switched off, so night hours count at once
  tzset();
  events::begin();
  button::begin();
  USBSerial.setTxTimeoutMs(0);   // never wait for a computer to read debug output (e.g. a sleeping laptop)

  // This chip powers and resets the panel: without it the screen stays black
  bool panelPower = false;
  for (int i = 0; i < 5 && !panelPower; i++) {
    if (i) delay(300);
    panelPower = displaychip::begin();
    if (!panelPower) events::add("display chip not answering (try %d)", i + 1);
  }
  touchOk = initTouch();
  notify::begin();
  USBSerial.printf("Touch: %s\n", touchOk ? "ok" : "not found");

  gfx->begin();
  panel::begin(rgbpanel);
  lv_init();

  // One internal-RAM draw buffer (flushing is a synchronous copy, so a second
  // buffer would not overlap anything). More lines = fewer passes per frame, but HTTPS needs a
  // lot of the same memory: with 80 lines and all pages no connection worked any more.
  const uint32_t bufPx = 480 * 60;
  lv_color_t *b1 = (lv_color_t *)heap_caps_malloc(bufPx * sizeof(lv_color_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
  lv_disp_draw_buf_init(&drawBuf, b1, NULL, bufPx);

  static lv_disp_drv_t dispDrv;
  lv_disp_drv_init(&dispDrv);
  dispDrv.hor_res = 480;
  dispDrv.ver_res = 480;
  dispDrv.flush_cb = dispFlush;
  dispDrv.draw_buf = &drawBuf;
  dispDrv.monitor_cb = dispMonitor;
  lv_disp_drv_register(&dispDrv);

  static lv_indev_drv_t indevDrv;
  lv_indev_drv_init(&indevDrv);
  indevDrv.type = LV_INDEV_TYPE_POINTER;
  indevDrv.read_cb = touchRead;
  lv_indev_drv_register(&indevDrv);

  const esp_timer_create_args_t tickArgs = { .callback = &lvglTick, .name = "lvgl_tick" };
  esp_timer_handle_t tick;
  esp_timer_create(&tickArgs, &tick);
  esp_timer_start_periodic(tick, LVGL_TICK_MS * 1000);

  bootMs = millis();
  arrangePages();
  news::wanted = pageIndex("news") >= 0;
  buildUi();
  weather::openRadar = radar::open;
  callscreen::build();
  dark::build();
  splash::build();
  // Before Wi-Fi, the news archive and the web server start, so nothing can slow it down
  bool byButton = esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT0;
  if (byButton) dark::touched();   // switched on by hand: lit, also at night
  if (byButton || !dark::isNight()) { showWifi(false); splash::welcome(dark::level); dark::everLit = true; }
  news::go = true;
  showWifi(false);
  lastSwitchMs = millis();

  WiFi.mode(WIFI_STA);
  WiFi.setHostname(HOSTNAME);
  WiFi.setAutoReconnect(true);
  WiFi.setSleep(false);   // USB powered; answers the Mac about 2-3x faster
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  // Downloads run on the other core; a slow server there must not count as a freeze. (Not with
  // disableCore0WDT(): that leaves an error being logged nonstop, which disturbs the picture.)
  const esp_task_wdt_config_t wdt = { .timeout_ms = 5000, .idle_core_mask = 0, .trigger_panic = true };
  esp_task_wdt_reconfigure(&wdt);
  enableLoopWDT();   // if the main loop ever freezes, restart after ~5 s instead of staying stuck
}

uint32_t stepMs = 0;
void step(const char *name) {
  uint32_t now = millis();
  if (now - stepMs > 300) stalls[stallCount++ % 12] = { name, stepMs, now - stepMs };
  stepMs = now;
}

void loop() {
  step("idle");
  static bool wasUp = false, serverStarted = false;
  bool up = WiFi.status() == WL_CONNECTED;
  if (up != wasUp) {
    wasUp = up;
    showWifi(up);
    events::add(up ? "Wi-Fi connected" : "Wi-Fi lost");
    USBSerial.printf("Wi-Fi %s %s\n", up ? "connected" : "lost", up ? WiFi.localIP().toString().c_str() : "");
    if (up && !serverStarted) { startServer(); serverStarted = true; }
  }
  // Built-in reconnect gives up in some cases, so start over every 30 s while offline
  static uint32_t wifiTryMs = 0;
  if (up) wifiTryMs = millis();
  else if (millis() - wifiTryMs > 30000) {
    wifiTryMs = millis();
    WiFi.disconnect();
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  }
  step("wifi");
  if (serverStarted) server.handleClient();
  step("web");

  weather::tick(up);
  radar::tick(dark::on);
  step("weather");
  news::tick();
  if (strcmp(pages[currentPage].id, "news") == 0 && !callscreen::covering() && !focus::on && !dark::on) news::stayed();
  claude::tick();
  agenda::tick();
  sessions::tick();
  football::tick(up && pageIndex("football") >= 0);
  if (strcmp(pages[currentPage].id, "football") == 0 && !callscreen::covering() && !focus::on && !dark::on) football::stayed(ROTATE_SECONDS * 1000UL, pinned || pagesOn == 1);
  if (holdUntil && (int32_t)(millis() - holdUntil) >= 0) holdUntil = 0;
  // A longer task is done, or a chat needs an answer: that page comes up once, for half a minute.
  // During a call, an open article or while the screen is dark it waits.
  if (!pinned && !focus::on && !dark::on && !callscreen::active() && !news::detailOpen() &&
      (!lastTouchMs || millis() - lastTouchMs > 15000) && !(holdUntil && (int32_t)(millis() - holdUntil) < 0) && pageIndex("sessions") >= 0 && sessions::wantsUp()) {
    int i = pageIndex("sessions");
    showPage(i, i > currentPage ? 1 : -1);
    holdUntil = millis() + 30000;
  }
  // A longer task is done and its costs are in: the spending comes up for a moment, then the
  // sessions page again if that was showing. The calendar's minute before a meeting is left alone.
  static uint32_t backAt = 0;
  bool held = holdUntil && (int32_t)(millis() - holdUntil) < 0;
  int spend = pageIndex("claude"), chats = pageIndex("sessions");
  if (spend >= 0 && !pinned && !focus::on && !dark::on && !callscreen::active() && !news::detailOpen() && !radar::on && currentPage != WEATHER &&
      (!lastTouchMs || millis() - lastTouchMs > 15000) && (!held || currentPage == chats || currentPage == spend) && claude::wantsUp()) {
    backAt = held && currentPage == chats ? (millis() + 9000) | 1 : 0;
    showPage(spend, spend > currentPage ? 1 : -1);
    claude::cameUp();
    holdUntil = millis() + 12000;
  }
  if (backAt && (int32_t)(millis() - backAt) >= 0) {
    backAt = 0;
    if (currentPage == spend && !pinned && !focus::on && !dark::on && !callscreen::active() && (!lastTouchMs || millis() - lastTouchMs > 15000)) {
      showPage(chats, chats > currentPage ? 1 : -1);
      holdUntil = millis() + 15000;
    }
  }
  // Five minutes before a meeting the calendar comes up and stays for a minute
  if (pageIndex("calendar") >= 0 && !pinned && !focus::on && !dark::on && !callscreen::covering() && !news::detailOpen() && agenda::dueSoon()) {
    int i = pageIndex("calendar");
    showPage(i, i > currentPage ? 1 : -1);
    holdUntil = millis() + 60000;
  }
  handleGesture();
  step("news");
  callscreen::tick();
  static uint32_t nextMs = 0;
  if (callscreen::covering() && millis() - nextMs > 500) {   // "next meeting" on the call screen
    nextMs = millis();
    String title;
    int start = 0, togo = 0;
    bool known = agenda::nextCall(callscreen::callSeconds(), title, start, togo);
    String when = togo < 60 ? "in " + String(togo) + " min" : togo < 180 ? "in " + String(togo / 60) + " h" + (togo % 60 ? " " + String(togo % 60) + " min" : String()) : "at " + agenda::clockText(start);
    callscreen::showNext(known, title, when, togo <= 5);
  }
  focus::tick();
  button::tick();
  splash::tick();
  dark::tick(callscreen::active());
  news::hold = callscreen::active();
  // While the call screen is hidden, the indicator takes the date's place in the header
  bool dateOff = callscreen::active() && callscreen::hidden;
  if (dateOff != lv_obj_has_flag(lblDate, LV_OBJ_FLAG_HIDDEN)) {   // only on a change: each call redraws it
    if (dateOff) lv_obj_add_flag(lblDate, LV_OBJ_FLAG_HIDDEN); else lv_obj_clear_flag(lblDate, LV_OBJ_FLAG_HIDDEN);
  }
  bool inView = !callscreen::covering() && !focus::on && !dark::on && !radar::on && !splash::covering() && !news::detailOpen();
  const char *id = pages[currentPage].id;
  if (inView && currentPage == WEATHER) weather::animate();
  if (inView && !strcmp(id, "calendar")) agenda::animate();
  claude::animate(inView && !strcmp(id, "claude"));
  sessions::animate(inView && !strcmp(id, "sessions"));
  tickUi();
  step("clock");
  lv_timer_handler();
  step("draw");
  delay(5);
}
