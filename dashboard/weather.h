#pragma once
// Weather page: current conditions + 3-day forecast from Open-Meteo (no API key), for up to
// 6 cities. The first is home: its temperature is on the header button. While the page is
// open the cities take turns. The list is saved on the board:
//   GET /weather                                  cities, and how the last "add" went
//   POST /weather?name=<city>, <country>          look a city up and add it (or give lat= and lon=)
//   DELETE /weather?name=<city>                   remove it
#include <lvgl.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <time.h>
#include <vector>
#include "page.h"
#include "settings.h"
#include "news.h"   // news::clean() turns names into characters the fonts have
#include "notify.h"
#include "HWCDC.h"
extern HWCDC USBSerial;

namespace weather {

struct Day { String date; int code = 3, rain = 0; float hi = 0, lo = 0; };
struct City {
  String name, place;       // short, and with region and country
  float lat = 0, lon = 0;
  bool has = false, day = true;
  float temp = 0, feels = 0, wind = 0;
  int humidity = 0, code = 3;
  Day days[4];              // today and the next three
};
const size_t MAX_CITIES = 6;
std::vector<City> cities;   // UI thread only; never empty: without any city it holds one without a name
size_t shown = 0;
uint32_t version = 0;       // counts changes to the list, so an older download isn't put on the wrong city
void (*openRadar)() = nullptr;   // set by the dashboard, see radar.h
String homeText = "--\xC2\xB0", lastAdd;

const uint32_t REFRESH_MS = 10UL * 60 * 1000;   // every 10 minutes
const uint32_t RETRY_MS = 60UL * 1000;          // after a failure

const uint32_t SUNNY = 0xFFC94D, CLOUDY = 0xD5DCE6, DARKCLOUD = 0x8E98A8, RAINY = 0x6CC4FF;
enum Kind { SUN, MOON, PARTLY, CLOUD, FOG, RAIN, SNOW, THUNDER };

Page *page;
lv_obj_t *icon, *lblHiLo, *statVal[3], *fcDay[3], *fcTemp[3], *fcRain[3], *fcIcon[3];
uint32_t nextFetchMs = 0;
String status = "not fetched yet";   // shown in GET / for debugging

const char *describe(int c) {
  switch (c) {
    case 0: return "Clear";
    case 1: return "Mainly clear";
    case 2: return "Partly cloudy";
    case 3: return "Overcast";
    case 45: case 48: return "Fog";
    case 51: case 53: case 55: return "Drizzle";
    case 56: case 57: return "Freezing drizzle";
    case 61: return "Light rain";
    case 63: return "Rain";
    case 65: return "Heavy rain";
    case 66: case 67: return "Freezing rain";
    case 71: case 73: case 75: case 77: return "Snow";
    case 80: case 81: return "Rain showers";
    case 82: return "Heavy showers";
    case 85: case 86: return "Snow showers";
    case 95: return "Thunderstorm";
    case 96: case 99: return "Thunderstorm, hail";
    default: return "Unknown";
  }
}

Kind kindOf(int c, bool day) {
  if (c <= 1) return day ? SUN : MOON;
  if (c == 2) return PARTLY;
  if (c == 3) return CLOUD;
  if (c == 45 || c == 48) return FOG;
  if ((c >= 71 && c <= 77) || c == 85 || c == 86) return SNOW;
  if (c >= 95) return THUNDER;
  return RAIN;
}

// ---- drawn icons, designed on a 100x100 grid and scaled ----
struct Canvas { lv_obj_t *parent; float s; };

lv_obj_t *blob(Canvas c, int x, int y, int w, int h, uint32_t color, lv_opa_t opa = LV_OPA_COVER, int radius = -1) {
  lv_obj_t *o = lv_obj_create(c.parent);
  lv_obj_remove_style_all(o);
  lv_obj_set_pos(o, x * c.s, y * c.s);
  lv_obj_set_size(o, max(1, (int)(w * c.s)), max(1, (int)(h * c.s)));
  lv_obj_set_style_radius(o, radius < 0 ? LV_RADIUS_CIRCLE : (int)(radius * c.s), 0);
  lv_obj_set_style_bg_opa(o, opa, 0);
  lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
  return o;
}

// The big icon moves: each part that does is noted here with its resting place
enum Move { DROP, FLAKE, DRIFT, ORBIT, TWINKLE, FLASH };
struct Mover { lv_obj_t *o; Move how; int x, y; float amount; uint32_t phase; };
std::vector<Mover> movers;

void moves(lv_obj_t *o, Move how, float amount, uint32_t phase = 0) {
  movers.push_back({ o, how, (int)lv_obj_get_style_x(o, 0), (int)lv_obj_get_style_y(o, 0), amount, phase });
}

void cloud(Canvas c, int x, int y, uint32_t col, float drift = 0) {
  lv_obj_t *parts[] = { blob(c, x + 16, y, 42, 42, col), blob(c, x + 42, y + 12, 34, 34, col), blob(c, x, y + 22, 82, 26, col, LV_OPA_COVER, 13) };
  if (drift) for (lv_obj_t *o : parts) moves(o, DRIFT, drift);
}

// big: the one that moves, with a few extra parts
void drawIcon(lv_obj_t *box, Kind k, float s, uint32_t bg, bool big = false) {
  if (big) movers.clear();
  lv_obj_clean(box);
  Canvas c{ box, s };
  float d = big ? 4 * s : 0;       // how far clouds drift
  switch (k) {
    case SUN:
      blob(c, 10, 10, 80, 80, SUNNY, LV_OPA_20);
      blob(c, 22, 22, 56, 56, SUNNY);
      if (big) for (int i = 0; i < 8; i++) moves(blob(c, 46, 46, 7, 7, SUNNY), ORBIT, 45 * s, i * 45);
      break;
    case MOON:
      blob(c, 18, 16, 64, 64, 0xE8ECF3);
      blob(c, 38, 6, 58, 58, bg);
      if (big) { moves(blob(c, 66, 20, 7, 7, 0xE8ECF3), TWINKLE, 0); moves(blob(c, 84, 42, 5, 5, 0xE8ECF3), TWINKLE, 0, 900); moves(blob(c, 58, 42, 4, 4, 0xE8ECF3), TWINKLE, 0, 1700); }
      break;
    case PARTLY:
      blob(c, 34, 2, 60, 60, SUNNY, LV_OPA_20);
      blob(c, 42, 10, 44, 44, SUNNY);
      cloud(c, 6, 44, CLOUDY, d);
      break;
    case CLOUD:
      cloud(c, 4, 22, DARKCLOUD, -d / 2);
      cloud(c, 14, 30, CLOUDY, d);
      break;
    case FOG:
      cloud(c, 9, 10, DARKCLOUD);
      for (int i = 0; i < 3; i++) {
        lv_obj_t *o = blob(c, 8 + i * 8, 66 + i * 11, 84 - i * 16, 6, CLOUDY, LV_OPA_COVER, 3);
        if (big) moves(o, DRIFT, i % 2 ? -d : d);
      }
      break;
    case RAIN:
      for (int i = 0; i < 3; i++) {   // drops come from behind the cloud
        lv_obj_t *o = blob(c, 24 + i * 20, 66 + (i % 2) * 8, 6, 18, RAINY, LV_OPA_COVER, 3);
        if (big) moves(o, DROP, s, i * 370);
      }
      cloud(c, 9, 10, CLOUDY);
      break;
    case SNOW:
      for (int i = 0; i < 3; i++) {
        lv_obj_t *o = blob(c, 22 + i * 20, 68 + (i % 2) * 10, 10, 10, 0xFFFFFF);
        if (big) moves(o, FLAKE, s, i * 900);
      }
      cloud(c, 9, 10, CLOUDY);
      break;
    case THUNDER: {
      cloud(c, 9, 10, DARKCLOUD);
      lv_obj_t *bolt = lv_label_create(box);
      lv_label_set_text(bolt, LV_SYMBOL_CHARGE);
      lv_obj_set_style_text_font(bolt, s > 0.6f ? &lv_font_montserrat_34 : &lv_font_montserrat_14, 0);
      lv_obj_set_style_text_color(bolt, lv_color_hex(SUNNY), 0);
      lv_obj_set_pos(bolt, 38 * s, 58 * s);
      if (big) moves(bolt, FLASH, 0);
      break;
    }
  }
}

// Called while the page is in view
void animate() {
  static uint32_t last = 0;
  uint32_t t = millis();
  if (t - last < 50) return;       // 20 steps a second are enough and leave time for everything else
  last = t;
  for (auto &m : movers) {
    int x = m.x, y = m.y, opa = 255;
    if (m.how == DROP || m.how == FLAKE) {
      uint32_t len = m.how == DROP ? 1100 : 3000;
      float p = (float)((t + m.phase) % len) / len;
      y = lroundf((36 + 50 * p) * m.amount);
      if (m.how == FLAKE) x += lroundf(4 * m.amount * sinf(p * 2 * M_PI));
      opa = p > 0.75f ? (1 - p) * 4 * 255 : 255;
    }
    else if (m.how == DRIFT) x += lroundf(m.amount * sinf(t % 7000 / 7000.0f * 2 * M_PI));
    else if (m.how == ORBIT) {
      float a = (m.phase + t % 24000 * 360 / 24000.0f) * M_PI / 180;
      x += lroundf(m.amount * cosf(a)); y += lroundf(m.amount * sinf(a));
    }
    else if (m.how == TWINKLE) opa = 140 + 115 * sinf((t + m.phase) % 2600 / 2600.0f * 2 * M_PI);
    else { uint32_t p = t % 3400; opa = p < 90 || (p > 190 && p < 300) ? 60 : 255; }
    if (x != lv_obj_get_style_x(m.o, 0) || y != lv_obj_get_style_y(m.o, 0)) lv_obj_set_pos(m.o, x, y);
    if (m.how == FLASH) { if (opa != lv_obj_get_style_text_opa(m.o, 0)) lv_obj_set_style_text_opa(m.o, opa, 0); }
    else if (m.how != DRIFT && m.how != ORBIT && opa != lv_obj_get_style_bg_opa(m.o, 0)) lv_obj_set_style_bg_opa(m.o, opa, 0);
  }
}

lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color, const char *txt = "") {
  lv_obj_t *l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  lv_label_set_text(l, txt);
  return l;
}

lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h) {
  lv_obj_t *b = lv_obj_create(parent);
  lv_obj_remove_style_all(b);
  lv_obj_set_pos(b, x, y);
  lv_obj_set_size(b, w, h);
  lv_obj_clear_flag(b, LV_OBJ_FLAG_CLICKABLE);
  return b;
}

int r(float v) { int x = lroundf(v); return x == 0 ? 0 : x; }   // avoid "-0"

const char *weekday(const char *date) {
  static const char *names[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
  struct tm t = {};
  if (sscanf(date, "%d-%d-%d", &t.tm_year, &t.tm_mon, &t.tm_mday) != 3) return "";
  t.tm_year -= 1900; t.tm_mon -= 1; t.tm_hour = 12;
  mktime(&t);
  return names[t.tm_wday];
}

void saveCities() {
  JsonDocument d;
  for (auto &c : cities) {
    JsonObject o = d.add<JsonObject>();
    o["n"] = c.name; o["p"] = c.place; o["la"] = c.lat; o["lo"] = c.lon;
  }
  String out;
  serializeJson(d, out);
  Preferences p;
  if (p.begin("weather", false)) { p.putString("cities", out); p.end(); }
}

void loadCities() {
  Preferences p;
  String in;
  if (p.begin("weather", true)) { in = p.getString("cities", ""); p.end(); }
  JsonDocument d;
  if (in.length() && deserializeJson(d, in) == DeserializationError::Ok)
    for (JsonObject o : d.as<JsonArray>()) {
      City c;
      c.name = o["n"].as<String>(); c.place = o["p"].as<String>(); c.lat = o["la"]; c.lon = o["lo"];
      if (c.name.length() && cities.size() < MAX_CITIES) cities.push_back(c);
    }
  if (cities.empty()) {
    City c;
    c.name = config::HOME.name; c.place = config::HOME.place; c.lat = config::HOME.lat; c.lon = config::HOME.lon;
    cities.push_back(c);
  }
}

bool noCity() { return !cities[0].name.length(); }

// A very long name is cut, so the button never reaches the time on the right
lv_obj_t *radarBtn;
void placeRadar() {
  const int MOST = 180;
  lv_obj_t *l = page->lblEyebrow;
  lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  lv_obj_set_size(l, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_update_layout(l);
  int w = lv_obj_get_width(l);
  if (w > MOST) {
    w = MOST;
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_size(l, w, lv_font_get_line_height(&lv_font_montserrat_14));
  }
  if (!radarBtn) return;
  lv_obj_set_pos(radarBtn, 16 + w + 12, -8);
  if (noCity()) lv_obj_add_flag(radarBtn, LV_OBJ_FLAG_HIDDEN); else lv_obj_clear_flag(radarBtn, LV_OBJ_FLAG_HIDDEN);
}

// Puts the shown city on the page
void render() {
  const City &c = cities[shown];
  String head = noCity() ? String("Weather") : c.name;   // the small line at the top of the card
  head.toUpperCase();
  lv_label_set_text(page->lblEyebrow, head.c_str());
  placeRadar();
  if (!c.has) {
    lv_label_set_text(page->lblValue, "--\xC2\xB0");
    lv_label_set_text(page->lblText, noCity() ? "No city yet" : "Loading...");
    lv_label_set_text(lblHiLo, noCity() ? "Add one, see README" : "");
    movers.clear();
    lv_obj_clean(icon);
    for (int i = 0; i < 3; i++) {
      lv_label_set_text(statVal[i], "--");
      for (lv_obj_t *o : { fcDay[i], fcRain[i], fcTemp[i] }) lv_label_set_text(o, "");
      lv_obj_clean(fcIcon[i]);
    }
    return;
  }
  lv_label_set_text_fmt(page->lblValue, "%d°", r(c.temp));
  lv_label_set_text(page->lblText, describe(c.code));
  lv_label_set_text_fmt(lblHiLo, "H %d°   L %d°", r(c.days[0].hi), r(c.days[0].lo));
  lv_label_set_text_fmt(statVal[0], "%d°", r(c.feels));
  lv_label_set_text_fmt(statVal[1], "%d%%", c.humidity);
  lv_label_set_text_fmt(statVal[2], "%d km/h", r(c.wind));
  drawIcon(icon, kindOf(c.code, c.day), 1.16f, theme::CARD_TOP, true);
  for (int i = 0; i < 3; i++) {
    const Day &d = c.days[i + 1];   // tomorrow onwards
    lv_label_set_text(fcDay[i], weekday(d.date.c_str()));
    if (d.rain >= 20) lv_label_set_text_fmt(fcRain[i], "%d%%", d.rain);
    else              lv_label_set_text(fcRain[i], "");
    lv_label_set_text_fmt(fcTemp[i], "%d°  #5D6778 %d°#", r(d.hi), r(d.lo));
    drawIcon(fcIcon[i], kindOf(d.code, true), 0.36f, theme::TILE);
  }
}

void select(size_t i) {
  if (i >= cities.size()) i = 0;
  if (i == shown) return;
  shown = i;
  render();
}
void step(int d) { select((shown + d + cities.size()) % cities.size()); }

// Re-lays out the generic card built by buildPage() for weather.
void build(Page &p, lv_obj_t *card) {
  page = &p;
  lv_obj_add_flag(p.lblTitle, LV_OBJ_FLAG_HIDDEN);

  // Big temperature
  lv_label_set_text(p.lblValue, "--°");
  lv_obj_set_width(p.lblValue, 250);
  lv_obj_align(p.lblValue, LV_ALIGN_TOP_LEFT, -2, 30);

  lv_label_set_text(p.lblText, "Loading...");
  lv_obj_set_width(p.lblText, 250);
  lv_obj_set_style_text_font(p.lblText, &lv_font_montserrat_22, 0);
  lv_obj_set_style_text_color(p.lblText, lv_color_hex(theme::TEXT), 0);
  lv_label_set_long_mode(p.lblText, LV_LABEL_LONG_DOT);
  lv_obj_align(p.lblText, LV_ALIGN_TOP_LEFT, 0, 94);

  lblHiLo = label(card, &lv_font_montserrat_16, theme::MUTED);
  lv_obj_align(lblHiLo, LV_ALIGN_TOP_LEFT, 0, 124);

  icon = box(card, 276, 26, 116, 116);

  // Next to the city name; placeRadar() moves it when the name changes
  lv_obj_t *b = radarBtn = lv_btn_create(card);
  lv_obj_remove_style_all(b);
  lv_obj_set_size(b, 92, 32);
  lv_obj_set_ext_click_area(b, 8);
  lv_obj_set_style_radius(b, 16, 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(theme::TILE), 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(0x33405A), LV_STATE_PRESSED);
  lv_obj_center(label(b, &lv_font_montserrat_14, RAINY, LV_SYMBOL_TINT "  Radar"));
  lv_obj_add_event_cb(b, [](lv_event_t *) { if (openRadar && tapClean()) openRadar(); }, LV_EVENT_CLICKED, NULL);
  lv_obj_add_event_cb(b, tapStart, LV_EVENT_PRESSED, NULL);

  // Stats row
  const char *caps[] = { "FEELS LIKE", "HUMIDITY", "WIND" };
  for (int i = 0; i < 3; i++) {
    lv_obj_t *col = box(card, i * 132, 166, 128, 44);
    lv_obj_t *cap = label(col, &lv_font_montserrat_12, theme::FAINT, caps[i]);
    lv_obj_set_style_text_letter_space(cap, 1, 0);
    statVal[i] = label(col, &lv_font_montserrat_20, theme::TEXT, "--");
    lv_obj_align(statVal[i], LV_ALIGN_TOP_LEFT, 0, 18);
  }

  // Forecast tiles
  for (int i = 0; i < 3; i++) {
    lv_obj_t *t = box(card, i * 132, 224, 124, 76);
    lv_obj_set_style_bg_color(t, lv_color_hex(theme::TILE), 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(t, 16, 0);
    lv_obj_set_style_pad_hor(t, 12, 0);
    lv_obj_set_style_pad_ver(t, 12, 0);
    fcDay[i] = label(t, &lv_font_montserrat_14, theme::MUTED);
    fcRain[i] = label(t, &lv_font_montserrat_12, RAINY);
    lv_obj_align(fcRain[i], LV_ALIGN_TOP_LEFT, 38, 2);
    fcTemp[i] = label(t, &lv_font_montserrat_18, theme::TEXT);
    lv_label_set_recolor(fcTemp[i], true);
    lv_obj_align(fcTemp[i], LV_ALIGN_BOTTOM_LEFT, 0, 0);
    fcIcon[i] = box(t, 64, 10, 36, 36);
  }
  drawIcon(icon, CLOUD, 1.16f, theme::CARD_TOP);
  loadCities();
  render();
}

// The download runs in the background, so a slow server never freezes the screen
// or delays the Mac's messages. tick() picks up the result on the UI thread.
JsonDocument doc;                                  // owned by the background task while busy
String fetchError, url;
uint32_t askedVersion = 0;
enum Fetch { IDLE, BUSY, DONE, FAILED };
volatile Fetch fetchState = IDLE;

bool download() {
  HTTPClient http;
  http.setTimeout(6000);
  http.useHTTP10(true);   // no chunked encoding, so we can parse the stream directly
  if (!http.begin(url)) { fetchError = "begin failed"; return false; }
  int code = http.GET();
  if (code != 200) { fetchError = "HTTP " + String(code); http.end(); return false; }
  doc.clear();
  DeserializationError err = deserializeJson(doc, http.getStream());
  http.end();
  if (err) { fetchError = String("JSON ") + err.c_str(); return false; }
  return true;
}

void fetchJob() { fetchState = download() ? DONE : FAILED; }

void makeUrl() {
  String la, lo;
  for (auto &c : cities) { if (la.length()) { la += ","; lo += ","; } la += String(c.lat, 4); lo += String(c.lon, 4); }
  url = "http://api.open-meteo.com/v1/forecast?latitude=" + la + "&longitude=" + lo +
    "&current=temperature_2m,apparent_temperature,relative_humidity_2m,weather_code,wind_speed_10m,is_day"
    "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max"
    "&timezone=auto&forecast_days=4";
  askedVersion = version;
}

bool apply() {
  for (size_t i = 0; i < cities.size(); i++) {   // several cities come as a list, one city by itself
    JsonObject o = doc.is<JsonArray>() ? doc[i].as<JsonObject>() : i ? JsonObject() : doc.as<JsonObject>();
    JsonObject cur = o["current"], daily = o["daily"];
    if (cur.isNull() || daily.isNull()) { fetchError = "answer incomplete"; return false; }
    City &c = cities[i];
    c.temp = cur["temperature_2m"]; c.feels = cur["apparent_temperature"]; c.wind = cur["wind_speed_10m"];
    c.humidity = cur["relative_humidity_2m"]; c.code = cur["weather_code"]; c.day = cur["is_day"] | 1;
    for (int d = 0; d < 4; d++) {
      c.days[d].date = daily["time"][d] | "";
      c.days[d].code = daily["weather_code"][d] | 3;
      c.days[d].rain = daily["precipitation_probability_max"][d] | 0;
      c.days[d].hi = daily["temperature_2m_max"][d]; c.days[d].lo = daily["temperature_2m_min"][d];
    }
    c.has = true;
  }
  render();
  homeText = String(r(cities[0].temp)) + "\xC2\xB0";
  page->updatedMs = millis();
  status = String(r(cities[0].temp)) + "C, " + describe(cities[0].code);
  return true;
}

// ---- adding and removing cities ----
String geoAsk, geoError;
City geoFound;
volatile Fetch geoState = IDLE;

String urlEncode(const String &t) {
  String out;
  char b[4];
  for (size_t i = 0; i < t.length(); i++) {
    uint8_t c = t[i];
    if (isalnum(c)) out += (char)c; else { snprintf(b, sizeof b, "%%%02X", c); out += b; }
  }
  return out;
}

// "<city>, <country>": looks up what is before the comma; everything after it must fit
// the country, its code or the region, since many places share a name.
void geoJob() {
  String name = geoAsk, rest;
  int comma = geoAsk.indexOf(',');
  if (comma >= 0) { name = geoAsk.substring(0, comma); rest = geoAsk.substring(comma + 1); }
  name.trim(); rest.trim(); rest.toLowerCase();
  geoError = "";
  HTTPClient http;
  http.setTimeout(6000);
  http.useHTTP10(true);
  JsonDocument d;
  http.begin("http://geocoding-api.open-meteo.com/v1/search?language=en&count=50&name=" + urlEncode(name));
  int code = http.GET();
  if (code != 200) geoError = "place search failed (HTTP " + String(code) + "), try again";
  else if (deserializeJson(d, http.getStream()) != DeserializationError::Ok) geoError = "place search failed, try again";
  http.end();
  if (geoError.length()) { geoState = FAILED; return; }
  for (JsonObject o : d["results"].as<JsonArray>()) {
    String country = o["country"] | "", region = o["admin1"] | "", cc = o["country_code"] | "";
    String where = "|" + cc + "|" + region + "|" + (o["admin2"] | "") + "|" + country + "|";
    where.toLowerCase();
    bool fits = true;
    for (int from = 0; from < (int)rest.length();) {
      int to = rest.indexOf(',', from);
      if (to < 0) to = rest.length();
      String part = rest.substring(from, to);
      part.trim();
      if (part.length()) fits = fits && where.indexOf(part.length() == 2 ? "|" + part + "|" : part) >= 0;
      from = to + 1;
    }
    if (!fits) continue;
    geoFound = City();
    geoFound.name = o["name"] | "";
    geoFound.place = geoFound.name + (region.length() ? ", " + region : String()) + (country.length() ? ", " + country : String());
    geoFound.lat = o["latitude"]; geoFound.lon = o["longitude"];
    geoState = DONE;
    return;
  }
  geoError = "no place found for \"" + geoAsk + "\"";
  geoState = FAILED;
}

bool insert(City c, String &error) {
  c.name = news::clean(c.name);
  c.place = news::clean(c.place);
  if (cities.size() >= MAX_CITIES) { error = "the list is full (6 cities)"; return false; }
  for (auto &o : cities) if (fabsf(o.lat - c.lat) < 0.02f && fabsf(o.lon - c.lon) < 0.02f) { error = o.name + " is already there"; return false; }
  if (noCity()) cities.clear();
  cities.push_back(c);
  version++;
  nextFetchMs = 0;
  saveCities();
  lastAdd = "added " + c.place;
  return true;
}

// From POST /weather. The search runs in the background; GET /weather tells how it went.
bool add(const String &name, const String &lat, const String &lon, String &error) {
  if (!name.length()) { error = "name is missing"; return false; }
  if (lat.length() && lon.length()) {
    City c;
    c.name = c.place = name; c.lat = lat.toFloat(); c.lon = lon.toFloat();
    if (fabsf(c.lat) > 90 || fabsf(c.lon) > 180) { error = "lat or lon out of range"; return false; }
    return insert(c, error);
  }
  if (cities.size() >= MAX_CITIES) { error = "the list is full (6 cities)"; return false; }
  if (geoState != IDLE) { error = "still looking up the last one"; return false; }
  geoAsk = name;
  geoState = BUSY;
  if (!notify::runInBackground(geoJob)) { geoState = IDLE; error = "busy, try again"; return false; }
  lastAdd = "looking up " + name;
  return true;
}

// Deleted in the background, where maps are also written: two tasks must not change files at once
String oldMap;
volatile bool removing = false;
void removeMapJob() { FFat.remove(oldMap); removing = false; }

bool removeCity(String name, String &error) {
  name.trim();
  for (size_t i = 0; i < cities.size(); i++) {
    if (noCity() || (!cities[i].name.equalsIgnoreCase(name) && !cities[i].place.equalsIgnoreCase(name))) continue;
    if (cities.size() == 1) { error = "the last city can't be removed"; return false; }
    if (removing) { error = "busy, try again"; return false; }
    if (news::fsOk) {
      oldMap = "/map_" + String(cities[i].lat, 3) + "_" + String(cities[i].lon, 3) + ".bin";   // its radar map
      removing = true;                          // before it starts: the job may finish first
      if (!notify::runInBackground(removeMapJob)) removing = false;
    }
    cities.erase(cities.begin() + i);
    if (shown > i || shown >= cities.size()) shown--;
    version++;
    homeText = cities[0].has ? String(r(cities[0].temp)) + "\xC2\xB0" : String("--\xC2\xB0");
    saveCities();
    render();
    return true;
  }
  error = "no such city";
  return false;
}

void citiesJson(JsonObject o) {
  o["showing"] = cities[shown].name;
  o["last_add"] = lastAdd;
  JsonArray list = o["cities"].to<JsonArray>();
  if (noCity()) return;
  for (auto &c : cities) {
    JsonObject e = list.add<JsonObject>();
    e["name"] = c.name; e["place"] = c.place; e["lat"] = c.lat; e["lon"] = c.lon;
    if (c.has) { e["temp"] = r(c.temp); e["text"] = describe(c.code); }
  }
}

// Call from loop(); starts a download when due and shows it when finished.
void tick(bool online) {
  if (geoState == DONE || geoState == FAILED) {
    String error = geoError;
    if (geoState == FAILED || !insert(geoFound, error)) lastAdd = "not added: " + error;
    geoState = IDLE;
  }
  if (fetchState == DONE || fetchState == FAILED) {
    bool ok = fetchState == DONE, old = askedVersion != version;   // the list changed meanwhile: ask again
    if (ok && !old) ok = apply();
    doc.clear();
    if (!ok && !old) { status = fetchError; lv_label_set_text(page->lblUpdated, "offline, retrying"); USBSerial.println("Weather: " + status); }
    nextFetchMs = old ? 0 : millis() + (ok ? REFRESH_MS : RETRY_MS);
    fetchState = IDLE;
  }
  if (fetchState != IDLE || !online || noCity() || (nextFetchMs && (int32_t)(millis() - nextFetchMs) < 0)) return;
  makeUrl();
  fetchState = BUSY;
  if (!notify::runInBackground(fetchJob)) { fetchError = "busy"; fetchState = FAILED; }
}

}  // namespace weather
