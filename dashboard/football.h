#pragma once
// Football page: the leagues in config.h, one after the other. Each time the page comes round it
// shows the next view: next games, last results, table (first half, then second half).
// It is part of the rotation only around match days, with the leagues that play; a swipe always gets there.
// The board fetches the data itself, so it also works while the Mac is off:
//   OpenLigaDB, or the official Fantasy Premier League data. No keys.
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <lvgl.h>
#include "football_data.h"
#include "news.h"
#include "notify.h"
#include "page.h"
#if __has_include("team_logo.h")
#include "team_logo.h"
#define HAS_TEAM_LOGO
#endif
#if __has_include("emblems.h")
#include "emblems.h"
#define HAS_EMBLEMS
#endif
#include "settings.h"

namespace football {

const int ROWS = 10, LEAGUES = config::count(config::LEAGUES), TEAM_VIEW = LEAGUES * 3, VIEWS = LEAGUES ? TEAM_VIEW + (config::TEAM.name[0] ? 1 : 0) : 1, ROW_H = 26, TOP = 30;
const int LEFT = 36;                   // the up/down buttons sit to the left of the lists
const uint32_t MANUAL_MS = config::PAUSE_AFTER_TOUCH_SECONDS * 1000UL;
const uint32_t REFRESH_MS = 3UL * 3600 * 1000, LIVE_MS = 10UL * 60 * 1000, RETRY_MS = 5UL * 60 * 1000, FIRST_MS = 20000;
const uint32_t AMBER = 0xF2B84B, BADGE = 0x2A3547;

Page *page;
League leagues[LEAGUES + 1];               // UI thread
int view = -1, half = 0;           // view: league * 3 + (0 next games, 1 results, 2 table); last: the one team
bool manual = false;               // chosen with the buttons: stays for MANUAL_MS
uint32_t setMs = 0, nextMs = FIRST_MS;
const int TEAM_GAMES = 5;
lv_obj_t *caption, *note, *games, *table, *team, *tmWho, *tmWhen, *tmIn;
lv_obj_t *tmDate[TEAM_GAMES - 1], *tmPill[TEAM_GAMES - 1], *tmSide[TEAM_GAMES - 1], *tmName[TEAM_GAMES - 1];
lv_obj_t *gWhen[ROWS], *gHome[ROWS], *gAway[ROWS], *gBadge[ROWS], *gScore[ROWS];
lv_obj_t *tPos[ROWS], *tName[ROWS], *tNum[ROWS][3];
lv_obj_t *gPic[ROWS][2], *tPic[ROWS], *tmPic[TEAM_GAMES];   // club emblems

// ---- download, in the background ----
League fetched[LEAGUES + 1];         // + 1: there may be none
String errors[LEAGUES + 1];           // empty: not fetched yet
bool got[LEAGUES + 1];
enum State { IDLE, BUSY, DONE };
volatile State state = IDLE;
uint32_t tookMs = 0, stackLeft = 0;

// ArduinoJson reads byte by byte, which is slow over HTTPS: hand it blocks
struct Blocks {
  NetworkClient &in;
  uint8_t buf[1024];
  int n = 0, at = 0;
  Blocks(NetworkClient &c) : in(c) {}
  bool fill() {
    uint32_t t0 = millis();
    while (!in.available()) {
      if (!in.connected() || millis() - t0 > 8000) return false;
      delay(2);
    }
    n = in.read(buf, sizeof buf);
    at = 0;
    return n > 0;
  }
  int read() { return at < n || fill() ? buf[at++] : -1; }
  size_t readBytes(char *out, size_t len) {
    size_t i = 0;
    for (int c; i < len && (c = read()) >= 0; i++) out[i] = c;
    return i;
  }
  bool find(const char *text) {    // text must not repeat its own beginning
    size_t k = 0, len = strlen(text);
    for (int c; k < len;) {
      if ((c = read()) < 0) return false;
      k = c == text[k] ? k + 1 : c == text[0];
    }
    return true;
  }
};

// Streams a JSON list; with "after" only the list that follows that text
bool getList(const String &url, JsonDocument &filter, JsonDocument &doc, String &error, const char *after = nullptr) {
  NetworkClientSecure client;
  client.useBuiltinCACertBundle();
  HTTPClient http;
  http.setTimeout(10000);
  http.useHTTP10(true);
  http.setUserAgent("desk-dashboard/1.0 (ESP32 hobby display)");
  if (!http.begin(client, url)) { error = "begin failed"; return false; }
  int code = http.GET();
  if (code != 200) { error = code < 0 ? http.errorToString(code) : "HTTP " + String(code); http.end(); return false; }
  auto in = std::unique_ptr<Blocks>(new Blocks(http.getStream()));
  bool ok = !after || in->find(after);
  if (!ok) error = "list not found";
  else {
    DeserializationError e = deserializeJson(doc, *in, DeserializationOption::Filter(filter));
    ok = !e && doc.is<JsonArray>() && doc.size();
    if (!ok) error = e ? String("JSON ") + e.c_str() : String("empty list");
  }
  http.end();
  return ok;
}

bool fetchLeague(int k, League &l, String &error) {
  JsonDocument filter, doc;
  const config::League &c = config::LEAGUES[k];
  if (c.source == config::OPENLIGADB) {
    time_t now = time(nullptr);
    struct tm t;
    localtime_r(&now, &t);
    int season = t.tm_year + 1900 - (t.tm_mon < 6);   // named after the year it starts in
    openLigaFilter(filter);
    if (!getList(String("https://api.openligadb.de/getmatchdata/") + c.id + "/" + season, filter, doc, error)) return false;
    readOpenLiga(doc, l);
  } else {
    premierFilter(filter);
    if (!getList("https://fantasy.premierleague.com/api/fixtures/", filter, doc, error)) return false;
    readPremier(doc, l);
    doc.clear();
    filter.clear();
    filter[0]["id"] = filter[0]["name"] = true;
    // A 1.8 MB file, but the team names are near its start: the rest isn't loaded
    if (!getList("https://fantasy.premierleague.com/api/bootstrap-static/", filter, doc, error, "\"teams\":")) return false;
    for (JsonObject o : doc.as<JsonArray>()) setName(l.teams[teamIndex(l, o["id"])], o["name"]);
  }
  for (auto &t : l.teams) {   // the fonts have no umlauts
    String n = t.name;
    const char *swap[][2] = { { "\xC3\xA4", "ae" }, { "\xC3\xB6", "oe" }, { "\xC3\xBC", "ue" }, { "\xC3\x84", "Ae" }, { "\xC3\x96", "Oe" }, { "\xC3\x9C", "Ue" }, { "\xC3\x9F", "ss" } };
    for (auto &s : swap) n.replace(s[0], s[1]);
    snprintf(t.name, sizeof t.name, "%s", news::clean(n).c_str());
  }
  finish(l);
  if (l.teams.size() < 10 || l.matches.empty()) { error = "list incomplete"; return false; }
  error = "ok";
  return true;
}

void job() {
  uint32_t t0 = millis();
  for (int k = 0; k < LEAGUES; k++) {
    fetched[k] = League();
    xSemaphoreTake(notify::tlsLock, portMAX_DELAY);
    String e;
    got[k] = fetchLeague(k, fetched[k], e);
    xSemaphoreGive(notify::tlsLock);
    errors[k] = e;
  }
  tookMs = millis() - t0;
  stackLeft = uxTaskGetStackHighWaterMark(NULL);
  state = DONE;
}

// ---- drawing ----
void show(lv_obj_t *o, bool on) {
  if (on == !lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
  if (on) lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color, int x, int y, int w, lv_text_align_t align) {
  lv_obj_t *l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  lv_obj_set_style_text_align(l, align, 0);
  lv_obj_set_pos(l, x, y);
  lv_obj_set_size(l, w, lv_font_get_line_height(font));
  lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
  lv_label_set_text(l, "");
  return l;
}

// ---- club emblems, from emblems.h (make emblems); without one there is just the name ----
#ifdef HAS_EMBLEMS
const int PIC = EMBLEM_SIZE;
#else
const int PIC = 0;
#endif
const int PIC_GAP = PIC ? 4 : 0;

lv_obj_t *emblem(lv_obj_t *parent) { lv_obj_t *o = lv_img_create(parent); lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); return o; }

// Shows the emblem of that club at x, y; false if there is none
bool setEmblem(lv_obj_t *o, const char *club, int x, int y) {
#ifdef HAS_EMBLEMS
  const int N = sizeof EMBLEMS / sizeof *EMBLEMS;
  static lv_img_dsc_t pics[N];
  for (int i = 0; i < N; i++) {
    if (strcmp(EMBLEMS[i].club, club)) continue;
    pics[i].header.cf = LV_IMG_CF_TRUE_COLOR_ALPHA;
    pics[i].header.w = pics[i].header.h = EMBLEM_SIZE;
    pics[i].data_size = sizeof EMBLEMS[i].pixels;
    pics[i].data = EMBLEMS[i].pixels;
    lv_img_set_src(o, &pics[i]);
    lv_obj_set_pos(o, x, y);
    show(o, true);
    return true;
  }
#endif
  show(o, false);
  return false;
}

int widthOf(const char *t, const lv_font_t *font) { lv_point_t p; lv_txt_get_size(&p, t, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE); return p.x; }

void renderGames(const League &l, bool played) {
  int round = 0;
  time_t now = time(nullptr);
  std::vector<Match> list = played ? results(l, round) : upcoming(l, now);
  if (!played && list.size()) {
    round = list[0].round;
    for (auto &m : list) if (m.round != round) round = 0;   // games moved from other rounds
  }
  String c = played ? "Results" : "Next games";
  if (round) c += "  \xE2\x80\xA2  " + String(round);
  lv_label_set_text(caption, c.c_str());
  lv_label_set_text(note, list.size() ? "" : played ? "No results yet this season." : "No more games this season.");
  // Fixtures need room for date and time; results only for the date
  int x = played ? LEFT + 44 : LEFT + (PIC ? 80 : 82), mid = played ? (PIC ? 234 : 224) : PIC ? 254 : 252, gap = played ? 23 : PIC ? 8 : 14;
  int w = mid - gap - PIC - PIC_GAP - x, ax = mid + gap + PIC + PIC_GAP, aw = 392 - ax;
  const lv_font_t *font = &lv_font_montserrat_16;      // one size for the whole list
  for (auto &m : list) if (widthOf(l.teams[m.home].name, font) > w || widthOf(l.teams[m.away].name, font) > aw) font = &lv_font_montserrat_14;
  int dy = font == &lv_font_montserrat_16 ? 3 : 4;
  for (int i = 0; i < ROWS; i++) {
    bool used = i < (int)list.size();
    for (lv_obj_t *o : { gWhen[i], gHome[i], gAway[i], gBadge[i] }) show(o, used);
    if (!used) { for (lv_obj_t *o : gPic[i]) show(o, false); continue; }
    const Match &m = list[i];
    struct tm t;
    char b[24];
    localtime_r(&m.at, &t);
    bool live = !played && m.at <= now;
    if (live) strcpy(b, "now");
    else strftime(b, sizeof b, played ? "%d.%m." : "%d.%m. %H:%M", &t);
    lv_label_set_text(gWhen[i], b);
    lv_obj_set_style_text_color(gWhen[i], lv_color_hex(live ? AMBER : theme::MUTED), 0);
    lv_label_set_text(gHome[i], l.teams[m.home].name);
    lv_label_set_text(gAway[i], l.teams[m.away].name);
    if (played) lv_label_set_text_fmt(gScore[i], "%d:%d", m.hs, m.as); else lv_label_set_text(gScore[i], "-");
    lv_obj_set_style_bg_opa(gBadge[i], played ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    int y = TOP + i * ROW_H;
    for (lv_obj_t *o : { gHome[i], gAway[i] }) { lv_obj_set_style_text_font(o, font, 0); lv_obj_set_height(o, lv_font_get_line_height(font)); }
    lv_obj_set_pos(gHome[i], x, y + dy);
    lv_obj_set_width(gHome[i], w);
    setEmblem(gPic[i][0], l.teams[m.home].name, mid - gap - PIC, y + 2);
    lv_obj_set_x(gBadge[i], mid - 20);
    setEmblem(gPic[i][1], l.teams[m.away].name, mid + gap, y + 2);
    lv_obj_set_pos(gAway[i], ax, y + dy);
    lv_obj_set_width(gAway[i], aw);
  }
}

void renderTable(const League &l) {
  int n = l.teams.size(), per = min(ROWS, (n + 1) / 2), from = half * per;
  lv_label_set_text_fmt(caption, "Table  \xE2\x80\xA2  %d-%d", from + 1, min(n, from + per));
  lv_label_set_text(note, "");
  for (int i = 0; i < ROWS; i++) {
    int k = from + i;
    bool used = i < per && k < n;
    for (lv_obj_t *o : { tPos[i], tName[i], tNum[i][0], tNum[i][1], tNum[i][2] }) show(o, used);
    if (!used) { show(tPic[i], false); continue; }
    const Team &t = l.teams[k];
    lv_label_set_text_fmt(tPos[i], "%d", k + 1);
    lv_label_set_text(tName[i], t.name);
    setEmblem(tPic[i], t.name, LEFT + 32, 46 + i * 26);
    lv_label_set_text_fmt(tNum[i][0], "%d", t.played);
    int d = t.goals - t.against;
    lv_label_set_text_fmt(tNum[i][1], d > 0 ? "+%d" : "%d", d);
    lv_label_set_text_fmt(tNum[i][2], "%d", t.points);
  }
}

// The league the one team plays in, and its place there; nullptr if it isn't loaded or not found
const League *teamLeague(int &who) {
  for (int k = 0; k < LEAGUES; k++)
    for (size_t i = 0; i < leagues[k].teams.size(); i++)
      if (strstr(leagues[k].teams[i].name, config::TEAM.name)) { who = i; return &leagues[k]; }
  return nullptr;
}

void renderTeam() {
  lv_label_set_text(page->lblEyebrow, config::TEAM.title);
  lv_obj_align_to(caption, page->lblEyebrow, LV_ALIGN_OUT_RIGHT_MID, 12, 0);
  show(games, false);
  show(table, false);
  time_t now = time(nullptr);
  bool waiting = false;
  for (int k = 0; k < LEAGUES; k++) waiting = waiting || leagues[k].teams.empty();
  int who = -1;
  const League *in = teamLeague(who);
  std::vector<Match> list;
  if (in) list = teamGames(*in, who, now, TEAM_GAMES);
  show(team, list.size());
  lv_label_set_text(caption, list.size() ? "Next games" : "");
  lv_label_set_text(note, list.size() ? "" : in ? "No more games this season." : waiting ? "Loading..." : "This club isn't in the chosen leagues.");
  for (size_t i = 0; i < TEAM_GAMES; i++) {
    bool used = i < list.size();
    if (i) for (lv_obj_t *o : { tmDate[i - 1], tmPill[i - 1], tmName[i - 1] }) show(o, used);
    if (!used) { show(tmPic[i], false); continue; }
    const Match &m = list[i];
    bool home = m.home == who;
    const char *other = in->teams[home ? m.away : m.home].name;
    struct tm t;
    char b[32];
    localtime_r(&m.at, &t);
    strftime(b, sizeof b, "%a %d.%m.  %H:%M", &t);
    if (i) {
      lv_label_set_text(tmDate[i - 1], b);
      lv_label_set_text(tmSide[i - 1], home ? "H" : "A");
      lv_obj_set_style_text_color(tmSide[i - 1], lv_color_hex(home ? theme::TEXT : theme::MUTED), 0);
      lv_label_set_text(tmName[i - 1], other);
      setEmblem(tmPic[i], other, LEFT + 194, 146 + (i - 1) * 38 + 2);
      continue;
    }
    lv_label_set_text_fmt(tmWho, home ? "vs %s" : "at %s", other);
    int at = lv_obj_get_style_x(tmIn, 0), shift = setEmblem(tmPic[0], other, at, 62) ? PIC + 8 : 0;
    lv_obj_set_x(tmWho, at + shift);
    lv_obj_set_width(tmWho, 392 - at - shift);
    lv_obj_set_style_text_font(tmWho, widthOf(lv_label_get_text(tmWho), &lv_font_montserrat_26) > 392 - at - shift ? &lv_font_montserrat_22 : &lv_font_montserrat_26, 0);
    lv_label_set_text(tmWhen, b);
    struct tm d = {};                       // whole days, counted from midnight
    localtime_r(&now, &d);
    d.tm_hour = t.tm_hour = 12; d.tm_min = t.tm_min = d.tm_sec = t.tm_sec = 0;
    d.tm_isdst = t.tm_isdst = -1;
    int days = lround(difftime(mktime(&t), mktime(&d)) / 86400.0);
    if (m.at <= now) lv_label_set_text(tmIn, "On now");
    else if (days < 2) lv_label_set_text(tmIn, days ? "Tomorrow" : "Today");
    else lv_label_set_text_fmt(tmIn, "In %d days", days);
  }
}

void render() {
  int v = max(view, 0), k = v / 3;
  if (!LEAGUES) {
    lv_label_set_text(page->lblEyebrow, "FOOTBALL");
    for (lv_obj_t *o : { games, table, team }) show(o, false);
    lv_label_set_text(note, "No leagues yet.\nAdd them in config.h.");
    lv_obj_set_height(note, LV_SIZE_CONTENT);
    return;
  }
  if (v == TEAM_VIEW) { renderTeam(); return; }
  show(team, false);
  const League &l = leagues[k];
  lv_label_set_text(page->lblEyebrow, config::LEAGUES[k].title);
  lv_obj_align_to(caption, page->lblEyebrow, LV_ALIGN_OUT_RIGHT_MID, 12, 0);
  bool any = l.teams.size();
  show(games, any && v % 3 < 2);
  show(table, any && v % 3 == 2);
  if (!any) {
    lv_label_set_text(caption, "");
    lv_label_set_text(note, !errors[k].length() ? "Loading..." : "No data right now, trying again soon.");
  } else if (v % 3 == 2) renderTable(l);
  else renderGames(l, v % 3 == 1);
}

void setView(int v, int h = 0) {
  view = (v + VIEWS) % VIEWS;
  half = h;
  manual = false;
  setMs = millis();
  render();
}

// The buttons: every table half is a stop of its own, and after the last one comes the first
void flip(int d) {
  int v = max(view, 0);
  if (v % 3 == 2 && v != TEAM_VIEW && half + d >= 0 && half + d <= 1) setView(v, half + d);
  else { v = (v + d + VIEWS) % VIEWS; setView(v, d < 0 && v % 3 == 2 && v != TEAM_VIEW ? 1 : 0); }
  manual = true;
}

// ---- match days ----
time_t testNow = 0;                // POST /test/football: pretend it is this time
time_t dayNow() { return testNow ? testNow : time(nullptr); }

bool inRotation() {
  if (!LEAGUES) return true;       // the page says how to add leagues
  for (auto &l : leagues) if (matchDay(l, dayNow())) return true;
  return false;
}

// The next view by itself: on a match day only of the leagues that play. The buttons reach all of them.
void advance() {
  int v = max(view, -1);
  bool any = LEAGUES && inRotation();
  for (int i = 0; i < VIEWS; i++) {
    v = (v + 1) % VIEWS;
    if (!any) break;
    int who;
    const League *l = v == TEAM_VIEW ? teamLeague(who) : &leagues[v / 3];
    if (l && matchDay(*l, dayNow())) break;
  }
  setView(v);
}

// Called every time the page comes into view
void top() { advance(); }

// Called while the page is on screen. turnMs: how long a page stays in the rotation;
// alone: no other page takes turns with it (pinned, or the only one)
void stayed(uint32_t turnMs, bool alone) {
  uint32_t t = millis() - setMs;
  if (manual && t < MANUAL_MS) return;
  if (alone && t >= turnMs) { advance(); return; }
  if (manual) return;               // the page is about to change anyway
  int h = view % 3 == 2 && view != TEAM_VIEW ? t / (turnMs / 2) % 2 : 0;
  if (h != half) { half = h; render(); }
}

void build(Page &p, lv_obj_t *card) {
  page = &p;
  for (lv_obj_t *o : { p.lblTitle, p.lblValue, p.lblText }) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
  caption = lv_label_create(card);
  lv_obj_set_style_text_font(caption, &lv_font_montserrat_12, 0);
  lv_obj_set_style_text_color(caption, lv_color_hex(theme::MUTED), 0);
  lv_label_set_text(caption, "");
  note = label(card, &lv_font_montserrat_18, theme::MUTED, LEFT, 140, 356, LV_TEXT_ALIGN_CENTER);
  for (lv_obj_t **o : { &games, &table, &team }) {
    *o = lv_obj_create(card);
    lv_obj_remove_style_all(*o);
    lv_obj_set_size(*o, 392, 306);
    lv_obj_clear_flag(*o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(*o, LV_OBJ_FLAG_CLICKABLE);
  }
  for (int i = 0; i < ROWS; i++) {
    int y = TOP + i * ROW_H;
    gWhen[i] = label(games, &lv_font_montserrat_14, theme::MUTED, LEFT, y + 4, 84, LV_TEXT_ALIGN_LEFT);
    gHome[i] = label(games, &lv_font_montserrat_16, theme::TEXT, 88, y + 3, 110, LV_TEXT_ALIGN_RIGHT);
    gAway[i] = label(games, &lv_font_montserrat_16, theme::TEXT, 250, y + 3, 140, LV_TEXT_ALIGN_LEFT);
    gBadge[i] = lv_obj_create(games);
    lv_obj_remove_style_all(gBadge[i]);
    lv_obj_set_pos(gBadge[i], 206, y + 1);
    lv_obj_set_size(gBadge[i], 40, 22);
    lv_obj_set_style_radius(gBadge[i], 7, 0);
    lv_obj_set_style_bg_color(gBadge[i], lv_color_hex(BADGE), 0);
    gScore[i] = lv_label_create(gBadge[i]);
    lv_obj_set_style_text_font(gScore[i], &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(gScore[i], lv_color_hex(theme::TEXT), 0);
    lv_obj_center(gScore[i]);
    for (lv_obj_t *&o : gPic[i]) o = emblem(games);
    tPic[i] = emblem(table);
    int ty = 46 + i * 26;
    tPos[i] = label(table, &lv_font_montserrat_16, theme::MUTED, LEFT - 4, ty, 26, LV_TEXT_ALIGN_RIGHT);
    tName[i] = label(table, &lv_font_montserrat_18, theme::TEXT, LEFT + 32 + PIC + (PIC ? 7 : 0), ty - 1, 172 - PIC - (PIC ? 7 : 0), LV_TEXT_ALIGN_LEFT);
    for (int c = 0; c < 3; c++) tNum[i][c] = label(table, c == 2 ? &lv_font_montserrat_18 : &lv_font_montserrat_16, c == 2 ? theme::TEXT : theme::MUTED, 240 + c * 52, ty - (c == 2), 44, LV_TEXT_ALIGN_RIGHT);
  }
  int tx = LEFT + 4;                 // the one team: logo and next game on top, the others below
#ifdef HAS_TEAM_LOGO
  static lv_img_dsc_t logo;
  logo.header.always_zero = 0;
  logo.header.cf = LV_IMG_CF_TRUE_COLOR_ALPHA;
  logo.header.w = logo.header.h = TEAM_LOGO_SIZE;
  logo.data_size = sizeof TEAM_LOGO;
  logo.data = TEAM_LOGO;
  lv_obj_t *pic = lv_img_create(team);
  lv_img_set_src(pic, &logo);
  lv_obj_set_pos(pic, tx, 30);
  tx += TEAM_LOGO_SIZE + 18;
#endif
  tmIn = label(team, &lv_font_montserrat_14, page->accent, tx, 34, 392 - tx, LV_TEXT_ALIGN_LEFT);
  tmWho = label(team, &lv_font_montserrat_26, theme::TEXT, tx, 56, 392 - tx, LV_TEXT_ALIGN_LEFT);
  tmWhen = label(team, &lv_font_montserrat_18, theme::MUTED, tx, 94, 392 - tx, LV_TEXT_ALIGN_LEFT);
  for (int i = 0; i < TEAM_GAMES - 1; i++) {
    int y = 146 + i * 38;
    tmDate[i] = label(team, &lv_font_montserrat_16, theme::MUTED, LEFT + 4, y + 3, 148, LV_TEXT_ALIGN_LEFT);
    tmPill[i] = lv_obj_create(team);
    lv_obj_remove_style_all(tmPill[i]);
    lv_obj_set_pos(tmPill[i], LEFT + 156, y);
    lv_obj_set_size(tmPill[i], 26, 25);
    lv_obj_set_style_radius(tmPill[i], 8, 0);
    lv_obj_set_style_bg_opa(tmPill[i], LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(tmPill[i], lv_color_hex(BADGE), 0);
    tmSide[i] = lv_label_create(tmPill[i]);
    lv_obj_set_style_text_font(tmSide[i], &lv_font_montserrat_14, 0);
    lv_obj_center(tmSide[i]);
    tmName[i] = label(team, &lv_font_montserrat_18, theme::TEXT, LEFT + 194 + PIC + (PIC ? 8 : 0), y + 2, 392 - LEFT - 194 - PIC - (PIC ? 8 : 0), LV_TEXT_ALIGN_LEFT);
  }
  for (lv_obj_t *&o : tmPic) o = emblem(team);
  for (int b = 0; LEAGUES && b < 2; b++) {      // same look and place as on the news page
    lv_obj_t *btn = lv_obj_create(card);
    lv_obj_remove_style_all(btn);
    lv_obj_set_pos(btn, -14, 26 + b * 138);
    lv_obj_set_size(btn, 38, 130);
    lv_obj_set_ext_click_area(btn, 5);
    lv_obj_set_style_radius(btn, 14, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(theme::TILE), 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x3A475C), LV_STATE_PRESSED);
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(btn, [](lv_event_t *e) { if (tapClean()) flip((int)(intptr_t)lv_event_get_user_data(e)); }, LV_EVENT_CLICKED, (void *)(intptr_t)(b ? 1 : -1));
    lv_obj_add_event_cb(btn, tapStart, LV_EVENT_PRESSED, NULL);
    lv_obj_t *arrow = lv_label_create(btn);
    lv_obj_set_style_text_font(arrow, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(arrow, lv_color_hex(theme::TEXT), 0);
    lv_label_set_text(arrow, b ? LV_SYMBOL_DOWN : LV_SYMBOL_UP);
    lv_obj_center(arrow);
  }
  const char *heads[] = { "PL", "+/-", "PTS" };
  for (int c = 0; c < 3; c++) lv_label_set_text(label(table, &lv_font_montserrat_12, theme::FAINT, 240 + c * 52, 28, 44, LV_TEXT_ALIGN_RIGHT), heads[c]);
  render();
}

bool gameOn() {
  time_t now = time(nullptr);
  for (auto &l : leagues) if (matchTime(l, now)) return true;
  return false;
}

void tick(bool online) {
  if (state == DONE) {
    bool all = true;
    for (int k = 0; k < LEAGUES; k++) all = all && got[k];
    for (int k = 0; k < LEAGUES; k++) if (got[k]) { leagues[k] = League(); std::swap(leagues[k], fetched[k]); }   // on a failure the old data stays
    if (all) page->updatedMs = millis();
    bool live = gameOn();
    nextMs = millis() + (!all ? RETRY_MS : live ? LIVE_MS : REFRESH_MS);
    state = IDLE;
    render();
  }
  // Around games every 10 minutes, otherwise every 3 hours; not during calls and not before the clock is set
  static uint32_t liveCheck = 0;
  if (state == IDLE && millis() - liveCheck > 60000) {
    liveCheck = millis();
    if (gameOn() && (int32_t)(nextMs - millis()) > (int32_t)LIVE_MS) nextMs = millis();
  }
  if (!LEAGUES || state != IDLE || !online || news::hold || (int32_t)(millis() - nextMs) < 0 || time(nullptr) < 1700000000) return;
  state = BUSY;
  if (!notify::runInBackground(job)) { state = IDLE; nextMs = millis() + 10000; }
}

void statusJson(JsonObject o) {
  o["view"] = view;
  o["half"] = half;
  for (int k = 0; k < LEAGUES; k++) o["leagues"][config::LEAGUES[k].title] = state == BUSY ? String("loading") : errors[k].length() ? errors[k] : String("not fetched yet");
  o["in_rotation"] = inRotation();
  for (int k = 0; k < LEAGUES; k++) o["match_day"][config::LEAGUES[k].title] = matchDay(leagues[k], dayNow());
  o["took_ms"] = tookMs;
  o["stack_left"] = stackLeft;
  o["next_in_s"] = (int32_t)(nextMs - millis()) / 1000;
}

}  // namespace football
