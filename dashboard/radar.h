#pragma once
// Rain radar over the city shown on the weather page (its "Radar" button).
// Rain: RainViewer, free for personal use, no key; newest picture, up to 10 minutes old.
// Map: OpenStreetMap, only loaded when you open a city's radar, darkened, then kept on the
// board (30 days). Both sources must be named on the screen.
// Loading runs in notify's background task; tick() shows the result.
#include <FFat.h>
#include <time.h>
#include "weather.h"
#include "archive.h"

extern "C" unsigned lodepng_decode32(unsigned char **out, unsigned *w, unsigned *h, const unsigned char *in, size_t size);   // LVGL's PNG decoder

namespace radar {

const int SIZE = 480, ZOOM = 7;                 // RainViewer's closest zoom; 512 px = one map tile, about 190 km at 54 degrees north
const uint32_t IDLE_CLOSE_MS = 120000, MAP_KEEP_S = 30UL * 86400;
const char *AGENT = "desk-dashboard/1.0 (ESP32 hobby display)";

lv_obj_t *root, *img, *dot, *name, *clockPill, *clock, *note;
lv_img_dsc_t dsc;
uint8_t *map = nullptr;                         // darkened map, one byte per pixel (PSRAM, kept)
uint16_t *pixels = nullptr;                     // finished picture
String mapFor;                                  // which city "map" holds
bool on = false;
uint32_t touchedMs = 0;

// One job at a time; the UI fills these before it starts and reads them after it ended
enum State { IDLE, BUSY, DONE, FAILED };
volatile State state = IDLE;
weather::City city;
String wanted, jobFor, error;                   // city keys
time_t frameAt = 0;
uint32_t tookMs = 0, stackLeft = 0;

String keyOf(const weather::City &c) { return String(c.lat, 3) + "_" + String(c.lon, 3); }

// Reads the whole answer. (HTTPClient's writeToStream waits without a pause, which blocks the
// processor core for as long as a server is slow.)
bool readAll(HTTPClient &http, std::vector<uint8_t> &data) {
  int len = http.getSize();
  if (len <= 0 || len > 600000) { error = "no length given"; return false; }
  data.resize(len);
  NetworkClient &in = http.getStream();
  int at = 0;
  for (uint32_t heard = millis(); at < len;) {
    int n = in.available();
    if (n > 0 && (n = in.read(data.data() + at, min(n, len - at))) > 0) { at += n; heard = millis(); continue; }
    if (!in.connected() || millis() - heard > 8000) { error = "stopped after " + String(at) + " of " + len + " bytes"; return false; }
    delay(2);
  }
  return true;
}

// Downloads a PNG and unpacks it to 4 bytes per pixel (free with lv_mem_free)
uint8_t *getPng(HTTPClient &http, unsigned size) {
  int code = http.GET();
  if (code != 200) { error = "HTTP " + String(code); http.end(); return nullptr; }
  std::vector<uint8_t> data;
  if (!readAll(http, data)) { http.getStream().stop(); http.end(); return nullptr; }
  http.end();
  uint8_t *px = nullptr;
  unsigned w = 0, h = 0;
  if (lodepng_decode32(&px, &w, &h, data.data(), data.size()) || w != size || h != size) {
    if (px) lv_mem_free(px);
    error = "bad picture";
    return nullptr;
  }
  return px;
}

bool loadMap(const String &key) {
  if (mapFor == key) return true;
  mapFor = "";
  String file = "/map_" + key + ".bin";
  bool stale = false, have = false;
  if (news::fsOk && FFat.exists(file)) {
    File f = FFat.open(file, "r");
    have = f && f.read(map, SIZE * SIZE) == SIZE * SIZE;
    stale = have && time(nullptr) - f.getLastWrite() > (time_t)MAP_KEEP_S;
    f.close();
  }
  if (have && !stale) { mapFor = key; return true; }

  // Zoom 8 at 256 px per tile has the same scale as zoom 7 at 512 px
  double n = 1 << (ZOOM + 1), rad = city.lat * M_PI / 180;
  int cx = (city.lon + 180) / 360 * n * 256, cy = (1 - asinh(tan(rad)) / M_PI) / 2 * n * 256;
  int left = cx - SIZE / 2, top = cy - SIZE / 2;
  bool ok = true;
  if (!have) memset(map, 0, SIZE * SIZE);
  uint8_t *fresh = (uint8_t *)ps_malloc(SIZE * SIZE);
  if (!fresh) { error = "memory full"; return have; }
  xSemaphoreTake(notify::tlsLock, portMAX_DELAY);
  {
    NetworkClientSecure client;
    client.useBuiltinCACertBundle();
    HTTPClient http;
    http.setReuse(true);
    http.setTimeout(8000);
    http.setUserAgent(AGENT);
    for (int ty = top / 256; ok && ty <= (top + SIZE - 1) / 256; ty++)
      for (int tx = left / 256; ok && tx <= (left + SIZE - 1) / 256; tx++) {
        uint8_t *px = nullptr;
        for (int attempt = 0; attempt < 2 && !px; attempt++) {
          http.begin(client, "https://tile.openstreetmap.org/" + String(ZOOM + 1) + "/" + tx + "/" + ty + ".png");
          px = getPng(http, 256);
        }
        if (!px) { error = "map: " + error; ok = false; break; }
        for (int y = 0; y < 256; y++) {
          int sy = ty * 256 + y - top;
          if (sy < 0 || sy >= SIZE) continue;
          for (int x = 0; x < 256; x++) {
            int sx = tx * 256 + x - left;
            if (sx < 0 || sx >= SIZE) continue;
            const uint8_t *p = px + (y * 256 + x) * 4;
            fresh[sy * SIZE + sx] = 255 - ((p[0] * 77 + p[1] * 150 + p[2] * 29) >> 8);   // light map to dark
          }
        }
        lv_mem_free(px);
        delay(1);
      }
  }
  xSemaphoreGive(notify::tlsLock);
  if (ok) {
    memcpy(map, fresh, SIZE * SIZE);
    if (news::fsOk) {
      File f = FFat.open(file, "w");
      bool saved = f && f.write(map, SIZE * SIZE) == SIZE * SIZE;
      f.close();
      if (!saved) FFat.remove(file);
    }
  }
  free(fresh);
  if (ok || have) { mapFor = key; error = ""; }   // an old map is better than none
  return ok || have;
}

bool loadRain() {
  String host, path;
  {
    HTTPClient http;
    http.setTimeout(8000);
    http.useHTTP10(true);
    http.setUserAgent(AGENT);
    http.begin("http://api.rainviewer.com/public/weather-maps.json");
    int code = http.GET();
    JsonDocument d;
    bool ok = code == 200 && deserializeJson(d, http.getStream()) == DeserializationError::Ok;
    http.end();
    JsonArray past = d["radar"]["past"];
    if (!ok || !past.size()) { error = "radar: HTTP " + String(code); return false; }
    JsonObject last = past[past.size() - 1];
    path = last["path"] | "";
    frameAt = last["time"] | 0;
  }
  HTTPClient http;
  http.setTimeout(8000);
  http.setUserAgent(AGENT);
  http.begin("http://tilecache.rainviewer.com" + path + "/512/" + ZOOM + "/" + String(city.lat, 4) + "/" + String(city.lon, 4) + "/2/1_1.png");
  uint8_t *px = getPng(http, 512);
  if (!px) { error = "radar: " + error; return false; }
  const int off = (512 - SIZE) / 2;
  for (int y = 0; y < SIZE; y++)
    for (int x = 0; x < SIZE; x++) {
      int v = map[y * SIZE + x];
      int r = 13 + v * 140 / 255, g = 18 + v * 150 / 255, b = 27 + v * 170 / 255;   // the dashboard's dark blue
      const uint8_t *p = px + ((y + off) * 512 + x + off) * 4;
      int a = p[3] * 217 / 255;                 // rain at 85%, so the map shows through
      r += (p[0] - r) * a / 255; g += (p[1] - g) * a / 255; b += (p[2] - b) * a / 255;
      pixels[y * SIZE + x] = (r >> 3) << 11 | (g >> 2) << 5 | b >> 3;
    }
  lv_mem_free(px);
  return true;
}

void job() {
  uint32_t t0 = millis();
  error = "";
  if (!map) map = (uint8_t *)ps_malloc(SIZE * SIZE);
  if (!pixels) pixels = (uint16_t *)ps_malloc(SIZE * SIZE * 2);
  bool ok = map && pixels;
  if (!ok) error = "memory full";
  ok = ok && loadMap(jobFor) && loadRain();
  tookMs = millis() - t0;
  stackLeft = uxTaskGetStackHighWaterMark(NULL);
  state = ok ? DONE : FAILED;
}

void showParts(bool picture, const char *text) {
  for (lv_obj_t *o : { img, dot, clockPill }) if (picture) lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
  lv_label_set_text(note, text);
}

void start() {
  jobFor = wanted;
  state = BUSY;
  if (!notify::runInBackground(job)) { error = "busy"; state = FAILED; }
}

void open() {
  const weather::City &c = weather::cities[weather::shown];
  on = true;
  touchedMs = millis();
  wanted = keyOf(c);
  lv_label_set_text(name, (String(LV_SYMBOL_LEFT "  ") + c.name).c_str());
  showParts(false, "Loading the radar...");
  lv_obj_clear_flag(root, LV_OBJ_FLAG_HIDDEN);
  if (state != BUSY) { city = c; start(); }     // otherwise tick() starts it afterwards
}

void close() {
  if (!on) return;
  on = false;
  lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
}

lv_obj_t *pill(lv_align_t where, int x) {
  lv_obj_t *p = lv_obj_create(root);
  lv_obj_remove_style_all(p);
  lv_obj_set_size(p, LV_SIZE_CONTENT, 42);
  lv_obj_set_style_pad_hor(p, 16, 0);
  lv_obj_set_style_radius(p, 21, 0);
  lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(p, lv_color_hex(theme::CARD_TOP), 0);
  lv_obj_align(p, where, x, 14);
  lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
  return p;
}

void build() {
  root = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(root);
  lv_obj_set_size(root, SIZE, SIZE);
  lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(root, lv_color_hex(theme::BG_TOP), 0);
  lv_obj_clear_flag(root, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(root, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(root, [](lv_event_t *) { touchedMs = millis(); }, LV_EVENT_PRESSED, NULL);

  img = lv_img_create(root);
  lv_obj_set_pos(img, 0, 0);

  dot = lv_obj_create(root);
  lv_obj_remove_style_all(dot);
  lv_obj_set_size(dot, 14, 14);
  lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(dot, lv_color_hex(0xFFC94D), 0);
  lv_obj_set_style_border_width(dot, 3, 0);
  lv_obj_set_style_border_color(dot, lv_color_hex(0xFFFFFF), 0);
  lv_obj_center(dot);

  note = weather::label(root, &lv_font_montserrat_18, theme::MUTED);
  lv_obj_set_width(note, 400);
  lv_obj_set_style_text_align(note, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_center(note);

  lv_obj_t *back = pill(LV_ALIGN_TOP_LEFT, 14);
  lv_obj_add_flag(back, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_ext_click_area(back, 14);
  lv_obj_set_style_bg_color(back, lv_color_hex(theme::TILE), LV_STATE_PRESSED);
  lv_obj_add_event_cb(back, [](lv_event_t *) { close(); }, LV_EVENT_CLICKED, NULL);
  name = weather::label(back, &lv_font_montserrat_18, theme::TEXT);
  lv_obj_align(name, LV_ALIGN_LEFT_MID, 0, 0);

  clockPill = pill(LV_ALIGN_TOP_RIGHT, -14);
  clock = weather::label(clockPill, &lv_font_montserrat_18, theme::TEXT);
  lv_obj_align(clock, LV_ALIGN_LEFT_MID, 0, 0);

  lv_obj_t *foot = lv_obj_create(root);
  lv_obj_remove_style_all(foot);
  lv_obj_set_size(foot, SIZE, 24);
  lv_obj_align(foot, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_set_style_bg_opa(foot, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(foot, lv_color_hex(theme::BG_TOP), 0);
  lv_obj_t *credit = weather::label(foot, &lv_font_montserrat_12, theme::MUTED, "Weather data by RainViewer  \xE2\x80\xA2  Map (c) OpenStreetMap contributors");
  lv_obj_center(credit);
  lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
}

void tick(bool dark) {
  if (state == DONE || state == FAILED) {
    bool ok = state == DONE;
    state = IDLE;
    if (on && jobFor != wanted) {               // another city was opened meanwhile
      for (auto &c : weather::cities) if (keyOf(c) == wanted) { city = c; start(); return; }
    }
    if (on && ok) {
      dsc.header.always_zero = 0;
      dsc.header.cf = LV_IMG_CF_TRUE_COLOR;
      dsc.header.w = dsc.header.h = SIZE;
      dsc.data_size = SIZE * SIZE * 2;
      dsc.data = (const uint8_t *)pixels;
      lv_img_set_src(img, &dsc);
      lv_obj_invalidate(img);
      struct tm t;
      char b[8];
      localtime_r(&frameAt, &t);
      strftime(b, sizeof b, "%H:%M", &t);
      lv_label_set_text(clock, b);
      showParts(true, "");
    } else if (on) showParts(false, "The radar isn't available right now.\nTry again in a few minutes.");
  }
  if (on && (dark || millis() - touchedMs > IDLE_CLOSE_MS)) close();
}

void statusJson(JsonObject o) {
  o["open"] = on;
  o["state"] = state == BUSY ? "loading" : "idle";
  o["error"] = state == BUSY ? String() : error;   // the background job writes it while busy
  o["took_ms"] = tookMs;
  o["stack_left"] = stackLeft;
}

}  // namespace radar
