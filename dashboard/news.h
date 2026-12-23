#pragma once
// News page: headlines from several RSS/Atom feeds, 3 on screen at a time.
// Feeds are fetched over verified HTTPS in a background task and stream-parsed
// (reading stops once only known articles follow, so big feeds are fine).
// Everything lands in the archive (archive.h). The list shows what you haven't seen
// yet first, then what you saw but didn't open, and opened articles last with a check.
// The up/down buttons flip through all headlines, 3 at a time.
// Tapping a headline opens a detail view (longer text + "Send to me" button);
// the button calls onSend() — the hook for a future action (e.g. WhatsApp/email).
#include "clock.h"
#include <vector>
#include <algorithm>
#include <lvgl.h>
#include <WiFi.h>
#include <Preferences.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <ArduinoJson.h>
#include <time.h>
#include "page.h"
#include "settings.h"
#include "archive.h"
#include "events.h"
#include "notify.h"
#include "HWCDC.h"
extern HWCDC USBSerial;
extern uint32_t lastTouchMs;

namespace news {

using config::FEEDS;   // the sources, in config.h
const int NFEEDS = config::count(FEEDS);
const int ENTRIES_SCAN = 50;                    // at most this many entries of a feed are looked at
const int KNOWN_RUN = 8;                        // so many known ones in a row: nothing new follows
const int VISITS_PER_SET = 3;                   // the same 3 headlines for this many visits, then the next 3
const uint32_t STAY_MS = 45000;                 // ...or this long, if the page stays on screen
const int PER_SCREEN = 3;
const int LIST_X = 36, LIST_W = 356, AGE_W = 86;            // headline text area; the up/down buttons sit to its left
const uint32_t REFRESH_MS = 30UL * 60 * 1000;   // refetch every 30 minutes
const uint32_t RETRY_MS = 5UL * 60 * 1000;      // sooner if nothing loaded

// ---- publish dates: RFC 822 ("Mon, 21 Dec 2026 14:00:00 GMT") and ISO 8601 ("2026-12-21T23:59:32+00:00") ----
int64_t daysFromCivil(int y, int m, int d) {   // days since 1970-01-01, no time zone involved
  y -= m <= 2;
  int64_t era = (y >= 0 ? y : y - 399) / 400;
  int yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

int zoneMinutes(const char *z) {   // "+0100", "-05:00", "Z", "GMT", "EST" -> minutes east of UTC
  while (*z == ' ') z++;
  if ((*z == '+' || *z == '-') && isdigit(z[1])) {
    int h = (z[1] - '0') * 10 + (z[2] - '0'), m = 0;
    const char *r = z + 3;
    if (*r == ':') r++;
    if (isdigit(r[0]) && isdigit(r[1])) m = (r[0] - '0') * 10 + (r[1] - '0');
    return (*z == '-' ? -1 : 1) * (h * 60 + m);
  }
  static const struct { const char *n; int m; } names[] = { { "EST", -300 }, { "EDT", -240 }, { "CST", -360 }, { "CDT", -300 }, { "PST", -480 }, { "PDT", -420 } };
  for (auto &x : names) if (!strncmp(z, x.n, 3)) return x.m;
  return 0;   // Z, GMT, UTC or unknown
}

time_t parseDate(const String &raw) {
  String s = raw; s.trim();
  int y, mo, d, h = 0, mi = 0, se = 0, used = 0;
  if (sscanf(s.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d%n", &y, &mo, &d, &h, &mi, &se, &used) == 6) {
    const char *z = s.c_str() + used;
    while (*z == '.' || isdigit(*z)) z++;   // fractional seconds
    return (time_t)(daysFromCivil(y, mo, d) * 86400 + h * 3600 + mi * 60 + se - zoneMinutes(z) * 60);
  }
  char mon[4] = "";
  const char *p = strchr(s.c_str(), ',');
  p = p ? p + 1 : s.c_str();
  if (sscanf(p, " %d %3s %d %d:%d:%d%n", &d, mon, &y, &h, &mi, &se, &used) == 6 ||
      sscanf(p, " %d %3s %d %d:%d%n", &d, mon, &y, &h, &mi, &used) == 5) {
    const char *months = "JanFebMarAprMayJunJulAugSepOctNovDec";
    const char *f = strstr(months, mon);
    if (!f || strlen(mon) != 3) return 0;
    if (y < 100) y += 2000;
    return (time_t)(daysFromCivil(y, (f - months) / 3 + 1, d) * 86400 + h * 3600 + mi * 60 + se - zoneMinutes(p + used) * 60);
  }
  return 0;
}

// "now", "12 min ago", "3 h ago", "2 d ago"; empty if unknown
String ageText(time_t at) {
  time_t now = time(nullptr);
  if (!at || now < 1700000000) return "";   // date or clock not known yet
  long m = (long)(now - at) / 60;
  if (m < 1) return "now";
  if (m < 60) return String(m) + " min ago";
  if (m < 48 * 60) return String(m / 60) + " h ago";
  return String(m / 1440) + " d ago";
}
// The source a link belongs to, or -1
int feedOf(const char *link) {
  for (int f = 0; f < NFEEDS; f++) if (!strncmp(link, FEEDS[f].site, strlen(FEEDS[f].site))) return f;
  return -1;
}
struct Click { String title, link; uint8_t feed; time_t at; };

// ---- shared between the fetch task and the UI ----
SemaphoreHandle_t lock;
std::vector<Item> items;           // the list as shown (copies from the archive)
volatile bool readUnsaved = false; // an article was opened, not saved yet
int nUnread = 0, nNew = 0;         // how many of them are not opened / not seen yet
String feedStatus[NFEEDS + 1];   // + 1: there may be none
int feedCount[NFEEDS + 1];
volatile bool go = false;          // set once the welcome is over
bool wanted = true;                // set before build(); false: no downloads (page not in config.h)
volatile bool dirty = false;
uint32_t fetchedMs = 0;
TaskHandle_t task;

// ---- UI-only state ----
Page *page;
lv_obj_t *slot[PER_SCREEN], *slotTitle[PER_SCREEN], *slotDesc[PER_SCREEN], *slotAge[PER_SCREEN], *slotCheck[PER_SCREEN];
lv_obj_t *detail, *dTitle, *dMeta, *dScroll, *dBody, *dSend, *dPage, *toast;
int dPageIdx = 0, dPages = 1, dStep = 0;   // page-flip state of the detail text
Item detailItem;
const uint32_t DETAIL_IDLE_CLOSE_MS = 90UL * 1000;   // close the detail view after 90 s untouched
int offset = 0, visits = 0;

// The daily summary, written by the Mac (POST /news/brief). Until "Read" is pressed
// the page always opens with it; then it is gone for that day and the headlines take over.
// The down button still leads past it to the headlines.
const int BRIEF_POINTS = 4;
String briefDate, briefRead, briefTitle, briefPoint[BRIEF_POINTS];   // dates as 2026-12-22
int briefStories = 0;
bool briefOn = false;                      // on screen instead of the headlines
lv_obj_t *briefBox, *briefDot[BRIEF_POINTS], *briefText[BRIEF_POINTS], *briefFrom, *briefHead, *readBtn, *readText, *readTick;
uint32_t readMs = 0;               // "Read" was pressed: the tick is being drawn

String todayText() {
  struct tm t;
  if (!localNow(&t)) return "";
  char b[12];
  strftime(b, sizeof b, "%Y-%m-%d", &t);
  return b;
}
bool briefReady() { return briefDate.length() && briefDate != briefRead && briefDate == todayText(); }
lv_obj_t *lblPos;
uint32_t setMs = 0;               // when the current 3 came up
int shownIdx[PER_SCREEN] = { -1, -1, -1 };
std::vector<Click> clicks;         // most recent last, max 20

// ================= sent articles (hidden for good) =================
// Hashes of the links already sent to the phone, oldest first. Saved to flash,
// so sent articles stay hidden after a restart.
const size_t MAX_HIDDEN = 240;
SemaphoreHandle_t hiddenLock;
std::vector<uint64_t> hidden;

uint64_t keyOf(const char *link, const char *title) {   // FNV-1a
  uint64_t h = 14695981039346656037ULL;
  for (const char *p = *link ? link : title; *p; p++) h = (h ^ (uint8_t)*p) * 1099511628211ULL;
  return h;
}
uint64_t keyOf(const Item &it) { return it.key; }

bool isHidden(uint64_t key) {
  xSemaphoreTake(hiddenLock, portMAX_DELAY);
  bool found = std::find(hidden.begin(), hidden.end(), key) != hidden.end();
  xSemaphoreGive(hiddenLock);
  return found;
}

void loadHidden() {
  hiddenLock = xSemaphoreCreateMutex();
  Preferences prefs;
  if (!prefs.begin("news", true)) return;   // nothing saved yet
  size_t n = prefs.getBytesLength("sent") / sizeof(uint64_t);
  if (n) { hidden.resize(n); prefs.getBytes("sent", hidden.data(), n * sizeof(uint64_t)); }
  briefRead = prefs.getString("briefRead", "");
  prefs.end();
}

// Adds or removes a key and saves the list. Returns false if saving failed.
bool setHidden(uint64_t key, bool on) {
  xSemaphoreTake(hiddenLock, portMAX_DELAY);
  hidden.erase(std::remove(hidden.begin(), hidden.end(), key), hidden.end());
  if (on) hidden.push_back(key);
  if (hidden.size() > MAX_HIDDEN) hidden.erase(hidden.begin());
  std::vector<uint64_t> copy = hidden;
  xSemaphoreGive(hiddenLock);

  Preferences prefs;
  if (!prefs.begin("news", false)) return false;
  size_t bytes = copy.size() * sizeof(uint64_t);
  bool ok = bytes ? prefs.putBytes("sent", copy.data(), bytes) == bytes : (!prefs.isKey("sent") || prefs.remove("sent"));
  prefs.end();
  return ok;
}

// ================= text cleanup =================
void putUtf8(String &s, uint32_t cp) {
  if (cp < 0x80) s += (char)cp;
  else if (cp < 0x800) { s += (char)(0xC0 | (cp >> 6)); s += (char)(0x80 | (cp & 0x3F)); }
  else if (cp < 0x10000) { s += (char)(0xE0 | (cp >> 12)); s += (char)(0x80 | ((cp >> 6) & 0x3F)); s += (char)(0x80 | (cp & 0x3F)); }
  else { s += (char)(0xF0 | (cp >> 18)); s += (char)(0x80 | ((cp >> 12) & 0x3F)); s += (char)(0x80 | ((cp >> 6) & 0x3F)); s += (char)(0x80 | (cp & 0x3F)); }
}

String decodeEntities(const String &in) {
  String out;
  out.reserve(in.length());
  for (size_t i = 0; i < in.length(); i++) {
    char c = in[i];
    if (c != '&') { out += c; continue; }
    int semi = in.indexOf(';', i);
    if (semi < 0 || semi - i > 10) { out += c; continue; }
    String e = in.substring(i + 1, semi);
    uint32_t cp = 0;
    if (e == "amp") cp = '&';
    else if (e == "lt") cp = '<';
    else if (e == "gt") cp = '>';
    else if (e == "quot") cp = '"';
    else if (e == "apos") cp = '\'';
    else if (e == "nbsp") cp = ' ';
    else if (e.startsWith("#x") || e.startsWith("#X")) cp = strtoul(e.c_str() + 2, nullptr, 16);
    else if (e.startsWith("#")) cp = strtoul(e.c_str() + 1, nullptr, 10);
    if (!cp) { out += c; continue; }
    putUtf8(out, cp);
    i = semi;
  }
  return out;
}

// The built-in fonts cover ASCII plus ° and •, so map common Unicode to those.
String toDisplayText(const String &in) {
  static const char *LATIN1 = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
  String out;
  out.reserve(in.length());
  bool space = true;   // collapse whitespace, trim the start
  auto add = [&](const char *s) {
    for (; *s; s++) {
      bool ws = *s == ' ';
      if (ws && space) continue;
      out += *s; space = ws;
    }
  };
  const uint8_t *p = (const uint8_t *)in.c_str();
  while (*p) {
    uint32_t cp; int n;
    if (*p < 0x80) { cp = *p; n = 1; }
    else if ((*p & 0xE0) == 0xC0) { cp = *p & 0x1F; n = 2; }
    else if ((*p & 0xF0) == 0xE0) { cp = *p & 0x0F; n = 3; }
    else { cp = *p & 0x07; n = 4; }
    for (int k = 1; k < n; k++) { if (!p[k]) { n = k; break; } cp = (cp << 6) | (p[k] & 0x3F); }
    p += n;

    char one[2] = { 0, 0 };
    if (cp == '\n' || cp == '\r' || cp == '\t' || cp == 0xA0 || (cp >= 0x2000 && cp <= 0x200A) || cp == 0x202F || cp == 0x205F) add(" ");
    else if (cp == 0x2010 || cp == 0x2011) add("-");
    else if (cp < 0x80) { one[0] = (char)cp; add(one); }
    else if (cp == 0x2018 || cp == 0x2019 || cp == 0x201A || cp == 0x2032) add("'");
    else if (cp == 0x201C || cp == 0x201D || cp == 0x201E || cp == 0x2033) add("\"");
    else if (cp == 0x2013 || cp == 0x2014 || cp == 0x2212) add("-");
    else if (cp == 0x2026) add("...");
    else if (cp == 0x2192) add("->");
    else if (cp == 0x00B0) add("\xC2\xB0");          // degree sign is in the font
    else if (cp == 0x2022 || cp == 0x00B7) add("\xE2\x80\xA2");   // bullet too
    else if (cp == 0x00DF) add("ss");
    else if (cp >= 0xC0 && cp <= 0xFF) { one[0] = LATIN1[cp - 0xC0]; add(one); }
    // anything else (emoji, CJK...) is dropped
  }
  out.trim();
  return out;
}

String clean(const String &raw) {
  String s = decodeEntities(raw);
  if (s.indexOf('&') >= 0) s = decodeEntities(s);   // some feeds double-escape
  s = toDisplayText(s);
  // Stripped HTML tags can leave "word ," / "( word" - tidy those up
  for (const char *p : { " ,", " .", " ;", " :", " !", " ?", " )" }) { String t = p; s.replace(t, t.substring(1)); }
  s.replace("( ", "(");
  return s;
}

// Streams HTML and keeps only the visible text (skips tags, <style>, <script>).
struct HtmlText {
  bool inTag = false, skip = false;
  String tag, out;
  size_t limit;
  HtmlText(size_t lim) : limit(lim) {}
  void put(char c) {
    if (inTag) {
      if (c == '>') {
        inTag = false;
        String t = tag; t.toLowerCase();
        if (t.startsWith("style") || t.startsWith("script")) skip = true;
        else if (t.startsWith("/style") || t.startsWith("/script")) skip = false;
        out += ' ';   // tags separate words
      } else if (tag.length() < 12) tag += c;
      return;
    }
    if (c == '<') { inTag = true; tag = ""; return; }
    if (!skip && out.length() < limit) out += c;
  }
  void put(const String &s) { for (size_t i = 0; i < s.length(); i++) put(s[i]); }
};

// Cut to about `max` characters at a word boundary.
String shorten(const String &s, size_t max) {
  if (s.length() <= max) return s;
  int cut = s.lastIndexOf(' ', max);
  if (cut < (int)max / 2) cut = max;
  String r = s.substring(0, cut);
  r.trim();
  while (r.length() && strchr(",.;:-", r[r.length() - 1])) r.remove(r.length() - 1);
  return r + "...";
}

String host(const String &url) {
  int a = url.indexOf("://");
  a = a < 0 ? 0 : a + 3;
  int b = url.indexOf('/', a);
  String h = url.substring(a, b < 0 ? url.length() : b);
  if (h.startsWith("www.")) h = h.substring(4);
  return h;
}

// "Article URL: https://x.com/... Comments URL: ... Points: 3 # Comments: 1" -> "x.com • 3 points • 1 comment"
String hnMeta(const String &text) {
  String out;
  int a = text.indexOf("Article URL:");
  if (a >= 0) {
    String url = text.substring(a + 12); url.trim();
    int sp = url.indexOf(' ');
    out = host(sp < 0 ? url : url.substring(0, sp));
  }
  auto num = [&](const char *key) -> int {
    int i = text.indexOf(key);
    return i < 0 ? -1 : text.substring(i + strlen(key)).toInt();
  };
  int pts = num("Points:"), com = num("# Comments:");
  if (pts >= 0) out += String(out.length() ? "  \xE2\x80\xA2  " : "") + pts + (pts == 1 ? " point" : " points");
  if (com >= 0) out += String("  \xE2\x80\xA2  ") + com + (com == 1 ? " comment" : " comments");
  return out;
}

// ================= streaming RSS/Atom parser =================
String attr(const String &tag, const char *name) {
  String key = String(" ") + name + "=\"";
  int i = tag.indexOf(key);
  if (i < 0) return "";
  i += key.length();
  int j = tag.indexOf('"', i);
  return j < 0 ? "" : tag.substring(i, j);
}

const int TEXT_MAX = 3400;   // characters of an article's text

struct Parser {
  std::vector<Item> &out;
  uint8_t feed;
  bool inTag = false, inItem = false, done = false, cdata = false;
  enum { NONE, TITLE, LINK, DESC, DATE, CATEGORY } cap = NONE;
  String tag, text, title, link, desc, date;
  bool skipped = false;         // in one of config::SKIP_CATEGORIES
  bool datePreferred = false;   // got <pubDate>/<published>, not just <updated>
  PsStr body;
  HtmlText html{ TEXT_MAX + 800 };   // visible text of the description
  bool haveDesc = false;
  int points = 0;          // Hacker News only
  int seen = 0;            // entries read, including hidden ones
  int oldRun = 0;          // too-old entries in a row
  int knownRun = 0;        // entries in a row that are in the archive already
  char prev1 = 0, prev2 = 0;

  Parser(std::vector<Item> &o, uint8_t f) : out(o), feed(f) {}

  void finishDesc() {
    // Escaped HTML (&lt;p&gt;...) arrives as text: decode it, then strip tags.
    if (text.length()) { String d = decodeEntities(text); if (d.indexOf('&') >= 0) d = decodeEntities(d); html.put(d); }
    String t = clean(html.out);
    int tail = t.lastIndexOf(" The article ");   // "The article ... appeared first on The Decoder."
    if (tail >= 0 && t.indexOf("appeared first on", tail) > 0) t.remove(tail);
    if (FEEDS[feed].hn) { desc = hnMeta(t); body = PsStr(desc); int i = t.indexOf("Points:"); points = i < 0 ? 0 : t.substring(i + 7).toInt(); }
    else { desc = shorten(t, 220); body = PsStr(shorten(t, TEXT_MAX)); }
    haveDesc = true;
    html = HtmlText(TEXT_MAX + 800);
  }

  void handleTag() {
    if (!tag.length() || tag[0] == '?' || tag[0] == '!') return;
    bool closing = tag[0] == '/';
    bool selfClosing = tag.endsWith("/");
    int start = closing ? 1 : 0, end = start;
    while (end < (int)tag.length() && tag[end] != ' ' && tag[end] != '/' && tag[end] != '\t' && tag[end] != '\n') end++;
    String name = tag.substring(start, end);
    name.toLowerCase();

    if (name == "item" || name == "entry") {
      if (!closing) { inItem = true; title = link = desc = date = ""; points = 0; skipped = datePreferred = false; body = PsStr(); haveDesc = false; cap = NONE; }
      else if (inItem) {
        String t = clean(title);
        if (t.length()) seen++;
        if (t.length() && !skipped && feedOf(link.c_str()) == feed) {
          time_t at = parseDate(date), now = time(nullptr);
          bool old = at && now > 1700000000 && now - at > MAX_AGE_S;
          oldRun = old ? oldRun + 1 : 0;
          uint64_t key = keyOf(link.c_str(), t.c_str());
          xSemaphoreTake(lock, portMAX_DELAY);
          knownRun = find(key) ? knownRun + 1 : 0;
          xSemaphoreGive(lock);
          if (!old && !isHidden(key)) {
            Item it;
            it.title = PsStr(t); it.desc = PsStr(desc); it.link = PsStr(link); it.body = body;
            it.key = key; it.at = at; it.feed = feed;
            // Hacker News: points. Feeds that list their top stories first: that order. The others: newest first.
            it.score = FEEDS[feed].hn ? points : FEEDS[feed].ranked ? -seen : 0;
            out.push_back(it);
          }
        }
        inItem = false;
        // Three old ones in a row: the rest of the feed is older still
        if (seen >= ENTRIES_SCAN || oldRun >= 3 || (knownRun >= KNOWN_RUN && !FEEDS[feed].hn)) done = true;   // HN: read on, for the points
      }
      return;
    }
    if (!inItem) return;
    if (name == "title") {
      if (!closing && !selfClosing) { cap = TITLE; text = ""; }
      else if (closing && cap == TITLE) { title = text; cap = NONE; }
    } else if (name == FEEDS[feed].descTag) {
      if (!closing && !selfClosing && !haveDesc) { cap = DESC; text = ""; html = HtmlText(TEXT_MAX + 800); }
      else if (closing && cap == DESC) { finishDesc(); cap = NONE; }
    } else if (name == "pubdate" || name == "published" || name == "dc:date" || name == "updated") {
      bool preferred = name != "updated";
      if (!closing && !selfClosing) { cap = DATE; text = ""; }
      else if (closing && cap == DATE) {
        if (preferred || !datePreferred) { date = text; datePreferred |= preferred; }
        cap = NONE;
      }
    } else if (name == "category") {
      if (!closing && !selfClosing) { cap = CATEGORY; text = ""; }
      else if (closing && cap == CATEGORY) {
        for (const char *c : config::SKIP_CATEGORIES) skipped |= *c && text == c;
        cap = NONE;
      }
    } else if (name == "link") {
      if (!closing) {
        String href = attr(tag, "href");
        if (href.length()) {
          String rel = attr(tag, "rel");
          if (!link.length() && (!rel.length() || rel == "alternate")) link = href;
        } else if (!selfClosing) { cap = LINK; text = ""; }
      } else if (cap == LINK) {
        if (!link.length()) { link = text; link.trim(); }
        cap = NONE;
      }
    }
  }

  void put(char c) {
    if (inTag) {
      if (cdata) {   // inside <![CDATA[ ... ]]>: content goes straight to the capture
        if (c == '>' && prev1 == ']' && prev2 == ']') {
          inTag = cdata = false;
          if (cap == DESC) { if (html.out.endsWith("]]")) html.out.remove(html.out.length() - 2); }
          else if (cap != NONE && text.endsWith("]]")) text.remove(text.length() - 2);
        } else if (cap == DESC) html.put(c);
        else if (cap != NONE && text.length() < 600) text += c;
        prev2 = prev1; prev1 = c;
        return;
      }
      if (c == '[' && tag == "![CDATA") { cdata = true; prev1 = prev2 = 0; return; }
      if (c == '>') { inTag = false; handleTag(); tag = ""; }
      else if (tag.length() < 600) tag += c;
      return;
    }
    if (c == '<') { inTag = true; tag = ""; return; }
    if (cap == DESC) { if (text.length() < 7000) text += c; }
    else if (cap != NONE && text.length() < 600) text += c;
  }
};

// True during a call. HTTPS leaves so little memory that Wi-Fi drops packets, which
// would delay the mute light by seconds. Set from loop(); downloads resume afterwards.
volatile bool hold = false;

bool fetchFeed(int f, std::vector<Item> &out, String &status) {
  NetworkClientSecure client;
  client.useBuiltinCACertBundle();   // verify the server certificate
  HTTPClient http;
  http.useHTTP10(true);              // no chunked encoding
  http.setTimeout(10000);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setUserAgent("esp32-desk-dashboard/1.0");
  if (!http.begin(client, FEEDS[f].url)) { status = "begin failed"; return false; }
  int code = http.GET();
  if (code != 200) { status = code < 0 ? http.errorToString(code) : "HTTP " + String(code); http.end(); return false; }

  Parser p(out, f);
  NetworkClient *s = http.getStreamPtr();
  uint8_t buf[512];
  size_t total = 0;
  uint32_t t0 = millis();
  while (!p.done && (s->connected() || s->available()) && total < 600000 && millis() - t0 < 25000) {
    if (hold) { http.end(); out.clear(); status = "paused during call"; return false; }
    int n = s->available();
    if (n <= 0) { delay(5); continue; }
    n = s->read(buf, min(n, (int)sizeof buf));
    for (int i = 0; i < n; i++) p.put((char)buf[i]);
    total += n;
  }
  http.end();
  status = p.seen ? "ok" : "no items";
  return p.seen > 0;   // a feed whose entries were all sent is still fine
}

volatile bool freshNews = false;      // the last fetch brought something new
int failedRounds = 0;                 // refreshes in a row where no feed could be read

// One HTTPS connection at a time (shared with the ntfy sender), and none during a call
bool fetchLocked(int f, std::vector<Item> &out, String &status) {
  while (hold) delay(500);
  xSemaphoreTake(notify::tlsLock, portMAX_DELAY);
  bool ok = fetchFeed(f, out, status);
  xSemaphoreGive(notify::tlsLock);
  return ok;
}

// Builds the list from the archive (call with the lock held)
void arrangeLocked() {
  arrange(items, NFEEDS, isHidden);
  nUnread = nNew = 0;
  for (auto &it : items) { nUnread += !it.readAt; nNew += !it.readAt && !it.seenAt; }
}

// Writes changed articles to flash (news task only). Every write makes the picture twitch
// for a moment, so what was merely shown waits for the next refresh (30 minutes); what you
// opened is saved within 2 minutes.
void saveChanges() {
  static std::vector<Item> batch;
  if (!fsOk) return;
  xSemaphoreTake(lock, portMAX_DELAY);
  std::vector<uint64_t> keys, texts;
  keys.swap(unsaved);
  texts.swap(unsavedText);
  readUnsaved = false;
  batch.clear();
  bool all = fileSize > FILE_MAX;
  if (all) batch = archive;
  else {
    for (uint64_t k : texts) if (Item *a = find(k)) batch.push_back(*a);
    for (uint64_t k : keys) if (Item *a = find(k)) batch.push_back(*a);
  }
  xSemaphoreGive(lock);
  if (keys.empty() && texts.empty() && !all) return;
  bool ok = true;
  if (all) ok = rewriteFile(batch);
  else {
    File f = FFat.open(FILE_NAME, "a");
    ok = f;
    for (auto &a : batch) ok = ok && writeRec(f, a, std::find(texts.begin(), texts.end(), a.key) != texts.end());
    if (f) { fileSize = f.size(); f.close(); }
  }
  batch.clear();
  if (!ok) events::add("news: saving failed");
}

// Before the device turns off: save, then stop, so that no write is cut off (news task only)
volatile bool closing = false, closed = false;
void stopIfClosing() {
  if (!closing) return;
  saveChanges();
  closed = true;
  vTaskSuspend(NULL);
}

void fetchAll() {
  bool anyOk = false;
  int added = 0;
  for (int f = 0; f < NFEEDS; f++) {
    stopIfClosing();
    std::vector<Item> got;
    String st;
    bool ok = fetchLocked(f, got, st);
    if (!ok) {   // one retry for flaky connections
      delay(2000);
      got.clear();
      ok = fetchLocked(f, got, st);
    }
    anyOk |= ok;
    xSemaphoreTake(lock, portMAX_DELAY);
    size_t before = archive.size();
    int n = ok ? merge(got) : 0;
    std::vector<Item> fresh(archive.begin() + before, archive.end());
    feedStatus[f] = st;
    xSemaphoreGive(lock);
    added += n;
    if (n && fsOk) {   // new articles are written with their text
      File file = FFat.open(FILE_NAME, "a");
      bool saved = file;
      for (auto &a : fresh) saved = saved && writeRec(file, a, true);
      if (file) { fileSize = file.size(); file.close(); }
      if (!saved) events::add("news: saving failed");
    }
    USBSerial.printf("News %s: %s (%d read, %d new), free heap %u, largest block %u\n", FEEDS[f].name, st.c_str(), got.size(), n, ESP.getFreeHeap(), ESP.getMaxAllocHeap());
  }
  // If nothing can be fetched for a long time (e.g. memory got fragmented), start afresh
  failedRounds = anyOk ? 0 : failedRounds + 1;
  if (failedRounds >= 4 && !hold && WiFi.status() == WL_CONNECTED) { saveChanges(); events::add("news: no feed reachable, restarting"); ESP.restart(); }
  xSemaphoreTake(lock, portMAX_DELAY);
  tidy();   // not saved: it comes to the same result after a restart
  for (int f = 0; f < NFEEDS; f++) feedCount[f] = 0;
  for (auto &a : archive) if (!a.gone && a.feed < NFEEDS) feedCount[a.feed]++;
  if (added) freshNews = true;
  if (anyOk) { fetchedMs = millis(); dirty = true; }
  xSemaphoreGive(lock);
}

void taskFn(void *) {
  while (!go) delay(10);           // reading the archive would disturb the welcome
  mountStorage();
  if (!wanted || !NFEEDS) { closed = true; task = nullptr; vTaskDelete(NULL); }   // page switched off: only the storage is used (radar maps)
  {   // what was collected before the restart is there right away
    xSemaphoreTake(lock, portMAX_DELAY);
    archive.reserve(400);
    loadArchive();
    for (auto &a : archive) {   // sources that were removed take their articles with them
      if (a.gone) continue;
      int f = feedOf(a.link.c_str());
      if (f >= 0) a.feed = f;
      else { a.gone = true; a.title = a.desc = a.link = a.body = PsStr(); }
    }
    if (archive.size()) freshNews = dirty = true;
    xSemaphoreGive(lock);
  }
  for (;;) {
    stopIfClosing();
    if (WiFi.status() != WL_CONNECTED) { delay(2000); continue; }
    delay(3000);   // let DNS/time settle after connecting
    if (!fetchedMs) {   // the clock is set now: sort out the stored articles before the first download
      xSemaphoreTake(lock, portMAX_DELAY);
      if (tidy()) freshNews = dirty = true;
      xSemaphoreGive(lock);
    }
    fetchAll();
    uint32_t t0 = millis(), wait = failedRounds ? RETRY_MS : REFRESH_MS;
    saveChanges();
    // Until the next refresh, or until refresh() wakes us
    while (millis() - t0 < wait && !closing && !ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(120000))) if (readUnsaved || unsavedText.size()) saveChanges();
  }
}

void refresh() { if (task) xTaskNotifyGive(task); }
void close() { closing = true; if (task) xTaskNotifyGive(task); else closed = true; }

// ================= UI =================
// Title gets up to 2 lines (3 without a description); the description fills the rest of the slot.
void layoutSlot(int k) {
  const lv_font_t *tf = &lv_font_montserrat_18;
  int lh = lv_font_get_line_height(tf);
  lv_label_set_long_mode(slotTitle[k], LV_LABEL_LONG_WRAP);   // measure the wrapped height...
  lv_obj_set_height(slotTitle[k], LV_SIZE_CONTENT);
  lv_obj_update_layout(slotTitle[k]);
  int most = lv_label_get_text(slotDesc[k])[0] ? 2 : 3;       // without a description the title may use its line
  int lines = constrain((lv_obj_get_height(slotTitle[k]) + 4) / (lh + 4), 1, most);
  lv_label_set_long_mode(slotTitle[k], LV_LABEL_LONG_DOT);    // ...then clamp
  int th = lines * lh + (lines - 1) * 4;
  lv_obj_set_height(slotTitle[k], th);
  int dy = th + 5;
  int dlh = lv_font_get_line_height(&lv_font_montserrat_14) + 2;
  int dlines = (70 - dy) / dlh;
  lv_obj_set_pos(slotDesc[k], 0, dy);
  lv_obj_set_height(slotDesc[k], max(0, dlines * dlh - 2));
}

void renderBrief() {
  const int FIRST = 30, SPACE = 222 - FIRST;       // between the heading and the button
  // Whole sentences if they fit, in smaller letters if need be; only then cut to two lines each
  int all = 0, n = 0;
  for (int pass = 0; pass < 3; pass++) {
    const lv_font_t *font = pass ? &lv_font_montserrat_14 : &lv_font_montserrat_16;
    const int lh = lv_font_get_line_height(font);
    all = n = 0;
    for (int k = 0; k < BRIEF_POINTS; k++) {
      bool has = briefPoint[k].length();
      for (lv_obj_t *o : { briefDot[k], briefText[k] }) { if (has) lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); }
      if (!has) continue;
      lv_obj_set_style_text_font(briefText[k], font, 0);
      lv_label_set_long_mode(briefText[k], LV_LABEL_LONG_WRAP);
      lv_obj_set_height(briefText[k], LV_SIZE_CONTENT);
      lv_label_set_text(briefText[k], briefPoint[k].c_str());
      lv_obj_update_layout(briefText[k]);
      int h = lv_obj_get_height(briefText[k]);
      if (pass == 2) h = min(h, 2 * lh + 3);
      lv_label_set_long_mode(briefText[k], LV_LABEL_LONG_DOT);
      lv_obj_set_height(briefText[k], h);
      all += h;
      n++;
    }
    if (all + (n - 1) * 5 <= SPACE) break;
  }
  int y = FIRST, gap = n > 1 ? constrain((SPACE - all) / (n - 1), 5, 14) : 0;
  for (int k = 0; k < BRIEF_POINTS; k++) {
    if (!briefPoint[k].length()) continue;
    lv_obj_set_pos(briefText[k], 28, y);
    lv_obj_set_pos(briefDot[k], 11, y + 7);
    y += lv_obj_get_style_height(briefText[k], 0) + gap;
  }
  lv_label_set_text_fmt(briefFrom, "From %d stories", briefStories);
  lv_label_set_text(lblPos, briefTitle.c_str());
}

void render() {
  if (briefOn) lv_obj_clear_flag(briefBox, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(briefBox, LV_OBJ_FLAG_HIDDEN);
  if (briefOn) { renderBrief(); setMs = millis(); return; }
  xSemaphoreTake(lock, portMAX_DELAY);
  int n = items.size();
  for (int k = 0; k < PER_SCREEN; k++) {
    shownIdx[k] = -1;
    const char *t = "", *d = "";
    if (!n && k == 0) { t = !NFEEDS ? "No news feeds yet. Add them in config.h." : fetchedMs ? "No new headlines" : "Fetching headlines..."; }
    else if (offset + k < n) {
      shownIdx[k] = offset + k;
      t = items[shownIdx[k]].title.c_str();
      lv_label_set_text(slotAge[k], ageText(items[shownIdx[k]].at).c_str());
      d = items[shownIdx[k]].desc.c_str();
    }
    if (shownIdx[k] < 0) lv_label_set_text(slotAge[k], "");
    bool read = shownIdx[k] >= 0 && items[shownIdx[k]].readAt;
    lv_obj_set_style_text_color(slotTitle[k], lv_color_hex(read ? theme::MUTED : theme::TEXT), 0);
    lv_obj_set_style_text_color(slotDesc[k], lv_color_hex(read ? theme::FAINT : theme::MUTED), 0);
    if (read) lv_obj_clear_flag(slotCheck[k], LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(slotCheck[k], LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(slotTitle[k], t);
    lv_label_set_text(slotDesc[k], d);
    layoutSlot(k);
  }
  String pos;
  if (n > PER_SCREEN) pos = String(offset + 1) + (offset + 1 < n ? "-" + String(min(offset + PER_SCREEN, n)) : String()) + " of " + n;
  if (nNew) pos += String(pos.length() ? "  \xE2\x80\xA2  " : "") + nNew + " new";
  else if (n && !nUnread) pos += String(pos.length() ? "  \xE2\x80\xA2  " : "") + "all read";
  lv_label_set_text(lblPos, pos.c_str());
  xSemaphoreGive(lock);
  setMs = millis();
}

// Notes that the headlines on screen had their time (or were opened). The list keeps
// its order until it is built again, so nothing moves while you page through it.
void mark(Item &it, bool read) {
  uint32_t now = clockOk() ? time(nullptr) : it.at;
  if (read ? it.readAt : it.seenAt) return;
  if (!it.readAt && !it.seenAt) nNew--;
  if (read) nUnread--;
  (read ? it.readAt : it.seenAt) = now;
  if (Item *a = find(it.key)) { a->readAt = it.readAt; a->seenAt = it.seenAt; }
  unsaved.push_back(it.key);
  if (read) readUnsaved = true;
}

void markShown() {
  xSemaphoreTake(lock, portMAX_DELAY);
  for (int i : shownIdx) if (i >= 0 && i < (int)items.size()) mark(items[i], false);
  xSemaphoreGive(lock);
}

// Build the list again and start at its top
void rebuild() {
  xSemaphoreTake(lock, portMAX_DELAY);
  arrangeLocked();
  xSemaphoreGive(lock);
  offset = 0; visits = 0;
  render();
}

// Buttons: move by whole screens of 3 headlines; wraps around at both ends
void flip(int screens) {
  if (briefOn && screens > 0) { briefOn = false; offset = 0; visits = 0; render(); return; }   // the summary sits above the first 3
  if (!briefOn && screens < 0 && !offset && briefReady()) { briefOn = true; markShown(); render(); return; }
  if (briefOn) { briefOn = false; offset = 0; }
  else
  markShown();
  xSemaphoreTake(lock, portMAX_DELAY);
  int n = items.size();
  xSemaphoreGive(lock);
  int total = (n + PER_SCREEN - 1) / PER_SCREEN;
  if (total > 1) offset = (((offset / PER_SCREEN + screens) % total + total) % total) * PER_SCREEN;
  visits = 0;
  render();
}

// By itself: the next 3, but only through what isn't read yet, then from the top again
void advance() {
  markShown();
  if (offset + PER_SCREEN >= nUnread) { rebuild(); return; }
  offset += PER_SCREEN;
  visits = 0;
  render();
}

// Called every time the news page comes into view: after a few visits, the next 3
void top() {
  if (briefReady()) { briefOn = true; offset = 0; render(); return; }   // until you confirm it
  briefOn = false;
  if (++visits > VISITS_PER_SET) { advance(); visits = 1; }
  else render();
}

bool detailOpen();

// Called while the page stays on screen (e.g. pinned)
void stayed() {
  if (!detailOpen() && millis() - setMs > STAY_MS && (!lastTouchMs || millis() - lastTouchMs > STAY_MS)) {
    if (!briefReady()) { advance(); return; }
    if (briefOn) return;
    markShown();   // you looked past the summary: back to it
    briefOn = true;
    offset = 0;
    render();
  }
}

// ---- up/down buttons: one step at a time ----
// After a flip, taps are ignored until the new headlines are fully drawn, plus a
// short settle time so a touch made during the redraw isn't counted afterwards.
const uint32_t FLIP_SETTLE_MS = 120;
bool flipDrawing = false;        // set by a flip, cleared once LVGL finished drawing
uint32_t flipDrawnMs = 0, flips = 0, tapsIgnored = 0;
bool pressOk = false;            // did the current touch start while the button was ready?

void onRendered() {              // called by the display driver after each finished redraw
  if (flipDrawing) { flipDrawing = false; flipDrawnMs = millis(); }
}

void flipButton(lv_event_t *e) {
  if (lv_event_get_code(e) == LV_EVENT_PRESSED) {
    pressOk = !flipDrawing && millis() - flipDrawnMs >= FLIP_SETTLE_MS;
    return;
  }
  if (!pressOk) { tapsIgnored++; return; }
  pressOk = false;
  if ((int)items.size() <= PER_SCREEN && !briefReady()) return;   // nothing more to show
  flipDrawing = true;
  flips++;
  flip((int)(intptr_t)lv_event_get_user_data(e));
}

// Only a clean tap opens a headline: remember where the finger landed, and
// ignore the click if it moved (a swipe that LVGL still reports as a click).
const int TAP_MAX_MOVE_PX = 15;
lv_point_t slotPress;
void slotPressed(lv_event_t *) { lv_indev_get_point(lv_indev_get_act(), &slotPress); }
bool cleanTap() {
  lv_point_t p;
  lv_indev_get_point(lv_indev_get_act(), &p);
  return abs(p.x - slotPress.x) <= TAP_MAX_MOVE_PX && abs(p.y - slotPress.y) <= TAP_MAX_MOVE_PX;
}

// Hide an article for good and take it off the list right away (UI thread only).
bool hideArticle(uint64_t key) {
  bool saved = setHidden(key, true);
  xSemaphoreTake(lock, portMAX_DELAY);
  for (int i = (int)items.size() - 1; i >= 0; i--) {
    if (keyOf(items[i]) != key) continue;
    nUnread -= !items[i].readAt;
    nNew -= !items[i].readAt && !items[i].seenAt;
    items.erase(items.begin() + i);
  }
  if (offset >= (int)items.size()) offset = 0;
  xSemaphoreGive(lock);
  render();
  return saved;
}

void layoutDetail();
lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color);

void hideToast(lv_timer_t *t) { lv_obj_add_flag(toast, LV_OBJ_FLAG_HIDDEN); lv_timer_del(t); }

void showToast(const char *msg) {
  lv_label_set_text(toast, msg);
  lv_obj_clear_flag(toast, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(toast);
  lv_timer_create(hideToast, 2000, NULL);
}

// ---- ACTION HOOK: the "Send to me" button ----
// Pushes the article to the phone via ntfy. Once it is delivered, tick() hides
// it for good; if sending fails it stays on the list so you can try again.
std::vector<uint64_t> sending;   // queued, result not back yet (UI thread only)

void onSend(const Item &it) {
  uint64_t key = keyOf(it);
  // One notification per article, however often the button is tapped
  if (std::find(sending.begin(), sending.end(), key) != sending.end()) { showToast("Already sending..."); return; }
  if (isHidden(key)) { showToast(LV_SYMBOL_OK "  Already sent"); return; }

  if (notify::enabled()) {
    if (!notify::send(it.title.c_str(), it.desc.c_str(), it.link.c_str(), key)) { showToast("Busy - try again in a moment"); return; }
    sending.push_back(key);
    showToast("Sending to your phone...");
  } else showToast(LV_SYMBOL_OK "  Saved (no ntfy topic set)");

  clicks.push_back({ it.title.c_str(), it.link.c_str(), it.feed, time(nullptr) });
  if (clicks.size() > 20) clicks.erase(clicks.begin());
  USBSerial.printf("News send: %s | %s\n", it.title.c_str(), it.link.c_str());
}

// Test helper (POST /news/send?slot=k): send the headline in slot k
bool sendSlot(int k) {
  if (k < 0 || k >= PER_SCREEN || shownIdx[k] < 0) return false;
  xSemaphoreTake(lock, portMAX_DELAY);
  Item it = shownIdx[k] < (int)items.size() ? items[shownIdx[k]] : Item{};
  xSemaphoreGive(lock);
  if (!it.title.length()) return false;
  onSend(it);
  return true;
}

// ---- page flipping (smooth scrolling of long text is too slow on this board) ----
void showDetailPage(int i) {
  dPageIdx = constrain(i, 0, dPages - 1);
  lv_obj_set_y(dBody, -dPageIdx * dStep);
  if (dPages > 1) { lv_label_set_text_fmt(dPage, "%d / %d", dPageIdx + 1, dPages); lv_obj_clear_flag(dPage, LV_OBJ_FLAG_HIDDEN); }
  else lv_obj_add_flag(dPage, LV_OBJ_FLAG_HIDDEN);
  lastTouchMs = millis();
}

// Page flips come from the main touch handler (dashboard.ino), which decides on the
// finger's start and end position, so one swipe is always exactly one page.
// d = +1 next, -1 previous; both wrap around.
void detailFlip(int d) { showDetailPage((dPageIdx + d + dPages) % dPages); }

bool detailTextHit(int x, int y) {   // is this point on the article text?
  lv_area_t a;
  lv_obj_get_coords(dScroll, &a);
  return x >= a.x1 && x <= a.x2 && y >= a.y1 && y <= a.y2;
}

// Test helper (POST /news/scrolltest): flip to the next page, wrapping around
void scrollTest() {
  if (!detail || lv_obj_has_flag(detail, LV_OBJ_FLAG_HIDDEN)) return;
  showDetailPage(dPageIdx + 1 < dPages ? dPageIdx + 1 : 0);
}

bool detailOpen() { return detail && !lv_obj_has_flag(detail, LV_OBJ_FLAG_HIDDEN); }

// Closing an article sends it to the bottom of the list with a checkmark; the next one moves up
void closeDetail() {
  if (!detailOpen()) return;
  lv_obj_add_flag(detail, LV_OBJ_FLAG_HIDDEN);
  xSemaphoreTake(lock, portMAX_DELAY);
  for (size_t i = 0; i < items.size(); i++) {
    if (items[i].key != detailItem.key || items[i].readAt) continue;
    Item it = items[i];
    mark(it, true);
    items.erase(items.begin() + i);
    items.insert(items.begin() + nUnread, it);   // first of the read ones
    break;
  }
  if (offset >= (int)items.size()) offset = 0;
  xSemaphoreGive(lock);
  render();
}

void openDetail(const Item &it) {
  detailItem = it;
  lv_label_set_text(dTitle, it.title.c_str());
  String meta = host(it.link.c_str());
  String age = ageText(it.at);
  if (age.length()) meta += "  \xE2\x80\xA2  " + age;
  lv_label_set_text(dMeta, meta.c_str());
  lv_label_set_text(dBody, it.body.length() ? it.body.c_str() : it.desc.length() ? it.desc.c_str()
                    : "The text isn't here yet: your Mac fetches it. You can still send the story to your phone.");
  layoutDetail();
  lv_obj_add_flag(toast, LV_OBJ_FLAG_HIDDEN);
  lv_obj_clear_flag(detail, LV_OBJ_FLAG_HIDDEN);
  lastTouchMs = millis();
}

// Open the detail view for on-screen slot k (also used by POST /news/open?slot=k for testing)
bool openSlot(int k) {
  if (k < 0 || k >= PER_SCREEN || shownIdx[k] < 0) return false;
  xSemaphoreTake(lock, portMAX_DELAY);
  Item it = shownIdx[k] < (int)items.size() ? items[shownIdx[k]] : Item{};
  xSemaphoreGive(lock);
  if (!it.title.length()) return false;
  openDetail(it);
  return true;
}

void slotClicked(lv_event_t *e) {
  int k = (int)(intptr_t)lv_event_get_user_data(e);
  if (!cleanTap()) return;
  if (shownIdx[k] < 0) return;
  xSemaphoreTake(lock, portMAX_DELAY);
  Item it = shownIdx[k] < (int)items.size() ? items[shownIdx[k]] : Item{};
  xSemaphoreGive(lock);
  if (it.title.length()) openDetail(it);
}

void buildDetail() {
  detail = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(detail);
  lv_obj_set_size(detail, 480, 480);
  lv_obj_set_style_bg_color(detail, lv_color_hex(theme::BG_TOP), 0);
  lv_obj_set_style_bg_opa(detail, LV_OPA_COVER, 0);
  lv_obj_add_flag(detail, LV_OBJ_FLAG_CLICKABLE);   // swallow touches meant for the pages below
  lv_obj_clear_flag(detail, LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_t *back = lv_btn_create(detail);
  lv_obj_remove_style_all(back);
  lv_obj_set_pos(back, 16, 14);
  lv_obj_set_size(back, 110, 44);
  lv_obj_set_style_radius(back, 22, 0);
  lv_obj_set_style_bg_color(back, lv_color_hex(0xFFFFFF), 0);
  lv_obj_set_style_bg_opa(back, LV_OPA_10, LV_STATE_PRESSED);
  lv_obj_add_event_cb(back, [](lv_event_t *) { closeDetail(); }, LV_EVENT_CLICKED, NULL);
  lv_obj_t *bl = lv_label_create(back);
  lv_label_set_text(bl, LV_SYMBOL_LEFT "  Back");
  lv_obj_set_style_text_font(bl, &lv_font_montserrat_18, 0);
  lv_obj_set_style_text_color(bl, lv_color_hex(theme::MUTED), 0);
  lv_obj_center(bl);

  dTitle = label(detail, &lv_font_montserrat_22, theme::TEXT);
  lv_obj_set_width(dTitle, 424);
  lv_obj_set_style_text_line_space(dTitle, 4, 0);
  lv_label_set_long_mode(dTitle, LV_LABEL_LONG_WRAP);
  lv_obj_set_pos(dTitle, 28, 66);

  dMeta = label(detail, &lv_font_montserrat_14, theme::FAINT);
  lv_obj_align_to(dMeta, dTitle, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 8);

  // Text window: not scrollable; swipe up/down or tap to flip pages
  dScroll = lv_obj_create(detail);
  lv_obj_remove_style_all(dScroll);
  lv_obj_set_width(dScroll, 424);
  lv_obj_clear_flag(dScroll, LV_OBJ_FLAG_SCROLLABLE);

  dBody = label(dScroll, &lv_font_montserrat_16, 0xC3CAD6);
  lv_obj_set_width(dBody, 424);
  lv_obj_set_style_text_line_space(dBody, 6, 0);
  lv_label_set_long_mode(dBody, LV_LABEL_LONG_WRAP);

  // Page counter: pill in the top-right corner, level with the Back button
  dPage = label(detail, &lv_font_montserrat_20, theme::TEXT);
  lv_obj_set_style_bg_color(dPage, lv_color_hex(theme::TILE), 0);
  lv_obj_set_style_bg_opa(dPage, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(dPage, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_pad_hor(dPage, 16, 0);
  lv_obj_set_style_pad_ver(dPage, 8, 0);
  lv_obj_align(dPage, LV_ALIGN_TOP_RIGHT, -24, 16);

  dSend = lv_btn_create(detail);
  lv_obj_remove_style_all(dSend);
  lv_obj_set_size(dSend, 424, 56);
  lv_obj_set_pos(dSend, 28, 404);
  lv_obj_set_style_radius(dSend, 28, 0);
  lv_obj_set_style_bg_opa(dSend, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(dSend, lv_color_hex(theme::GOOD), 0);
  lv_obj_set_style_bg_color(dSend, lv_color_hex(0x3FBF8F), LV_STATE_PRESSED);
  lv_obj_add_event_cb(dSend, [](lv_event_t *) { onSend(detailItem); }, LV_EVENT_CLICKED, NULL);
  lv_obj_t *sl = lv_label_create(dSend);
  lv_label_set_text(sl, LV_SYMBOL_ENVELOPE "   Send to me");
  lv_obj_set_style_text_font(sl, &lv_font_montserrat_20, 0);
  lv_obj_set_style_text_color(sl, lv_color_hex(0x0B0F17), 0);
  lv_obj_center(sl);

  toast = lv_label_create(detail);
  lv_obj_set_style_text_font(toast, &lv_font_montserrat_16, 0);
  lv_obj_set_style_text_color(toast, lv_color_hex(theme::TEXT), 0);
  lv_obj_set_style_bg_color(toast, lv_color_hex(0x2A3444), 0);
  lv_obj_set_style_bg_opa(toast, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(toast, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_pad_hor(toast, 16, 0);
  lv_obj_set_style_pad_ver(toast, 8, 0);
  lv_obj_align(toast, LV_ALIGN_BOTTOM_MID, 0, -72);
  lv_obj_add_flag(toast, LV_OBJ_FLAG_HIDDEN);

  lv_obj_add_flag(detail, LV_OBJ_FLAG_HIDDEN);
}

// Body area sits between the meta line and the button; recomputed per item.
void layoutDetail() {
  lv_obj_update_layout(detail);
  lv_obj_align_to(dMeta, dTitle, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 8);
  lv_obj_update_layout(detail);
  int top = lv_obj_get_y(dMeta) + lv_obj_get_height(dMeta) + 16;
  // Window height = whole number of lines, so pages never cut a line in half
  int lineH = lv_font_get_line_height(&lv_font_montserrat_16) + 6;
  int lines = max(1, (380 - top) / lineH);
  dStep = lines * lineH;
  lv_obj_set_pos(dScroll, 28, top);
  lv_obj_set_height(dScroll, dStep - 6);
  lv_obj_set_y(dBody, 0);
  lv_obj_update_layout(dBody);
  dPages = max(1, (int)((lv_obj_get_height(dBody) + 6 + dStep - 1) / dStep));
  showDetailPage(0);
}

lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color) {
  lv_obj_t *l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  lv_label_set_text(l, "");
  return l;
}

// "Read" pressed: the button turns green and the tick draws itself, then the summary goes
const uint32_t TICK_MS = 380, TICK_STAY_MS = 350;
void drawTick(float x) {
  static lv_point_t p[3];
  const float w[3] = { 0, 10, 30 }, h[3] = { 11, 21, 0 };
  int n = x < 0.33f ? 2 : 3;
  for (int i = 0; i < 3; i++) p[i] = { (lv_coord_t)w[i], (lv_coord_t)h[i] };
  float part = n == 2 ? x / 0.33f : (x - 0.33f) / 0.67f;
  p[n - 1] = { (lv_coord_t)lroundf(w[n - 2] + (w[n - 1] - w[n - 2]) * part), (lv_coord_t)lroundf(h[n - 2] + (h[n - 1] - h[n - 2]) * part) };
  lv_line_set_points(readTick, p, n);
}
void readPressed(lv_event_t *) {
  if (readMs) return;
  readMs = millis() | 1;
  lv_obj_set_style_bg_color(readBtn, lv_color_hex(theme::GOOD), 0);
  lv_obj_add_flag(readText, LV_OBJ_FLAG_HIDDEN);
  drawTick(0);
  lv_obj_clear_flag(readTick, LV_OBJ_FLAG_HIDDEN);
}

// "Read": the summary is gone for that day, also after a restart
void setBriefRead(bool read) {
  briefRead = read ? briefDate : String();
  Preferences prefs;
  if (prefs.begin("news", false)) { prefs.putString("briefRead", briefRead); prefs.end(); }
  if (read && briefOn) { briefOn = false; offset = 0; visits = 0; render(); }
}

// From the Mac: {"date":"2026-12-22","title":"Today in Science","stories":34,"points":["...", ...]}
bool setBrief(const String &json) {
  JsonDocument d;
  if (deserializeJson(d, json) || !d["date"].is<const char *>() || !d["points"].is<JsonArray>() || !d["points"].size()) return false;
  String was = briefDate + briefPoint[0];
  briefDate = d["date"].as<const char *>();
  briefTitle = clean(String(d["title"] | "Today"));
  briefStories = d["stories"] | 0;
  for (int k = 0; k < BRIEF_POINTS; k++) briefPoint[k] = clean(String(d["points"][k] | ""));
  if (briefOn && was != briefDate + briefPoint[0]) render();
  return true;
}

void briefJson(JsonObject o) {
  o["date"] = briefDate;
  o["read"] = briefRead;
  o["waiting"] = briefReady();
  o["on_screen"] = briefOn;
}

// For the Mac: articles whose feed sent no real text (some do), see mac/actions/articles.py
void shortJson(JsonObject o) {
  JsonArray a = o["links"].to<JsonArray>();
  xSemaphoreTake(lock, portMAX_DELAY);
  for (auto &it : items) if (!it.rich && it.body.length() < 1000) a.add(it.link.c_str());
  xSemaphoreGive(lock);
}

// The Mac's answer: {"link":"...","text":"paragraph\nparagraph"}
bool setText(const String &json) {
  JsonDocument d;
  if (deserializeJson(d, json)) return false;
  String in = d["text"] | "", out;
  uint64_t key = keyOf(d["link"] | "", "");
  for (int i = 0; i < (int)in.length();) {   // clean() joins lines, so one paragraph at a time
    int e = in.indexOf('\n', i);
    if (e < 0) e = in.length();
    String p = clean(in.substring(i, e));
    if (p.length()) out += String(out.length() ? "\n\n" : "") + p;
    i = e + 1;
  }
  if (out.length() < 100) return false;
  out = shorten(out, 4000);   // the archive stores up to 4096 bytes
  xSemaphoreTake(lock, portMAX_DELAY);
  Item *a = find(key);
  bool ok = a && !a->gone;
  if (ok) {
    // Short pieces often leave their opening paragraph to the feed
    String lead = a->body.c_str();
    if (!a->rich && out.length() < 1200 && lead.length() >= 100 && out.indexOf(lead.substring(0, 30)) < 0) out = lead + "\n\n" + out;
    a->body = PsStr(out);
    a->rich = true;
    if (a->desc.length() < 60) {   // none, or only a "PLUS: ..." teaser
      int e = out.indexOf("\n\n");
      a->desc = PsStr(shorten(e < 0 ? out : out.substring(0, e), 220));
    }
    for (auto &it : items) if (it.key == key) { it.body = a->body; it.desc = a->desc; it.rich = true; }
    unsavedText.push_back(key);
    dirty = true;   // the description on screen may have changed
  }
  xSemaphoreGive(lock);
  return ok;
}

// For the Mac: what was published since then (Unix time), read or not
void digestJson(JsonObject o, time_t since) {
  o["fetched"] = fetchedMs > 0;
  JsonArray a = o["items"].to<JsonArray>();
  xSemaphoreTake(lock, portMAX_DELAY);
  for (auto &it : archive) {
    if (it.gone || it.at < since) continue;
    JsonObject x = a.add<JsonObject>();
    x["source"] = FEEDS[it.feed].name;
    x["title"] = it.title.c_str();
    x["text"] = it.desc.c_str();
  }
  xSemaphoreGive(lock);
}

void buildBrief(lv_obj_t *card) {
  briefBox = lv_obj_create(card);   // covers the headlines, not the up/down buttons
  lv_obj_remove_style_all(briefBox);
  lv_obj_set_pos(briefBox, LIST_X - 10, 24);
  lv_obj_set_size(briefBox, LIST_W + 20, 276);
  lv_obj_set_style_bg_color(briefBox, lv_color_hex(theme::CARD_TOP), 0);
  lv_obj_set_style_bg_opa(briefBox, LV_OPA_COVER, 0);
  lv_obj_add_flag(briefBox, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(briefBox, LV_OBJ_FLAG_SCROLLABLE);
  for (int k = 0; k < BRIEF_POINTS; k++) {
    briefDot[k] = lv_obj_create(briefBox);
    lv_obj_remove_style_all(briefDot[k]);
    lv_obj_set_size(briefDot[k], 6, 6);
    lv_obj_set_style_radius(briefDot[k], 3, 0);
    lv_obj_set_style_bg_opa(briefDot[k], LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(briefDot[k], lv_color_hex(page->accent), 0);
    briefText[k] = label(briefBox, &lv_font_montserrat_16, theme::TEXT);
    lv_obj_set_width(briefText[k], LIST_W - 22);
    lv_obj_set_style_text_line_space(briefText[k], 3, 0);
  }
  briefHead = label(briefBox, &lv_font_montserrat_20, page->accent);   // so it isn't taken for headlines
  lv_label_set_text(briefHead, "Summary");
  lv_obj_set_pos(briefHead, 11, 0);
  briefFrom = label(briefBox, &lv_font_montserrat_12, theme::FAINT);
  lv_obj_align(briefFrom, LV_ALIGN_BOTTOM_LEFT, 11, -20);
  lv_obj_t *b = readBtn = lv_btn_create(briefBox);
  lv_obj_remove_style_all(b);
  lv_obj_set_size(b, 112, 44);
  lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, -10, -4);
  lv_obj_set_ext_click_area(b, 6);
  lv_obj_set_style_radius(b, 22, 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(theme::TILE), 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(0x3A475C), LV_STATE_PRESSED);
  lv_obj_add_event_cb(b, readPressed, LV_EVENT_CLICKED, NULL);
  lv_obj_t *l = readText = label(b, &lv_font_montserrat_16, theme::GOOD);
  lv_label_set_text(l, LV_SYMBOL_OK "  Read");
  lv_obj_center(l);
  readTick = lv_line_create(b);
  lv_obj_set_size(readTick, 36, 28);
  lv_obj_align(readTick, LV_ALIGN_CENTER, 3, 3);
  lv_obj_set_style_line_width(readTick, 4, 0);
  lv_obj_set_style_line_rounded(readTick, true, 0);
  lv_obj_set_style_line_color(readTick, lv_color_hex(0x10141C), 0);
  lv_obj_clear_flag(readTick, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_flag(readTick, LV_OBJ_FLAG_HIDDEN);
  lv_obj_add_flag(briefBox, LV_OBJ_FLAG_HIDDEN);
}

void build(Page &p, lv_obj_t *card) {
  page = &p;
  lock = xSemaphoreCreateMutex();
  loadHidden();
  lv_obj_add_flag(p.lblTitle, LV_OBJ_FLAG_HIDDEN);
  lv_obj_add_flag(p.lblValue, LV_OBJ_FLAG_HIDDEN);
  lv_obj_add_flag(p.lblText, LV_OBJ_FLAG_HIDDEN);

  for (int k = 0; k < PER_SCREEN; k++) {
    if (k) {   // hairline divider
      lv_obj_t *d = lv_obj_create(card);
      lv_obj_remove_style_all(d);
      lv_obj_set_size(d, LIST_W, 1);
      lv_obj_set_pos(d, LIST_X, 26 + k * 92 - 4);
      lv_obj_set_style_bg_color(d, lv_color_hex(0xFFFFFF), 0);
      lv_obj_set_style_bg_opa(d, LV_OPA_10, 0);
    }
    lv_obj_t *s = lv_obj_create(card);
    lv_obj_remove_style_all(s);
    lv_obj_set_pos(s, LIST_X - 10, 26 + k * 92);
    lv_obj_set_size(s, LIST_W + 20, 84);
    lv_obj_set_style_pad_hor(s, 10, 0);
    lv_obj_set_style_pad_ver(s, 7, 0);
    lv_obj_set_style_radius(s, 14, 0);
    lv_obj_set_style_bg_color(s, lv_color_hex(0xFFFFFF), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(s, LV_OPA_10, LV_STATE_PRESSED);
    lv_obj_add_flag(s, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(s, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s, slotClicked, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)k);
    lv_obj_add_event_cb(s, slotPressed, LV_EVENT_PRESSED, NULL);
    slot[k] = s;

    slotTitle[k] = label(s, &lv_font_montserrat_18, theme::TEXT);
    lv_obj_set_width(slotTitle[k], LIST_W - AGE_W);   // room for the age on the right

    slotAge[k] = label(s, &lv_font_montserrat_12, theme::FAINT);
    lv_obj_set_width(slotAge[k], AGE_W - 6);
    lv_obj_set_style_text_align(slotAge[k], LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(slotAge[k], LV_ALIGN_TOP_RIGHT, 0, 4);
    slotCheck[k] = label(s, &lv_font_montserrat_14, theme::GOOD);   // "read"
    lv_label_set_text(slotCheck[k], LV_SYMBOL_OK);
    lv_obj_align(slotCheck[k], LV_ALIGN_TOP_RIGHT, 0, 24);
    lv_obj_add_flag(slotCheck[k], LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_text_line_space(slotTitle[k], 4, 0);
    lv_label_set_long_mode(slotTitle[k], LV_LABEL_LONG_DOT);

    slotDesc[k] = label(s, &lv_font_montserrat_14, theme::MUTED);
    lv_obj_set_width(slotDesc[k], LIST_W);
    lv_obj_set_style_text_line_space(slotDesc[k], 2, 0);
    lv_label_set_long_mode(slotDesc[k], LV_LABEL_LONG_DOT);
  }

  // Narrow up/down buttons in the left margin, together as tall as the list
  for (int b = 0; b < 2; b++) {
    lv_obj_t *btn = lv_obj_create(card);
    lv_obj_remove_style_all(btn);
    lv_obj_set_pos(btn, -14, 26 + b * 138);
    lv_obj_set_size(btn, 38, 130);
    lv_obj_set_ext_click_area(btn, 5);   // a little easier to hit than it looks
    lv_obj_set_style_radius(btn, 14, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(theme::TILE), 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x3A475C), LV_STATE_PRESSED);
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
    for (lv_event_code_t ev : { LV_EVENT_PRESSED, LV_EVENT_CLICKED })
      lv_obj_add_event_cb(btn, flipButton, ev, (void *)(intptr_t)(b ? 1 : -1));
    lv_obj_t *arrow = label(btn, &lv_font_montserrat_18, theme::TEXT);
    lv_label_set_text(arrow, b ? LV_SYMBOL_DOWN : LV_SYMBOL_UP);
    lv_obj_center(arrow);
  }

  lblPos = label(card, &lv_font_montserrat_12, theme::FAINT);
  lv_obj_set_pos(lblPos, 92, 2);

  buildBrief(card);
  buildDetail();

  render();
  xTaskCreatePinnedToCore(taskFn, "news", 16384, NULL, 1, &task, 0);
}

void setBriefRead(bool read);
void animateRead() {
  static uint32_t last = 0;
  if (!readMs || millis() - last < 25) return;
  last = millis();
  uint32_t t = millis() - readMs;
  drawTick(min(1.0f, t / (float)TICK_MS));
  if (t < TICK_MS + TICK_STAY_MS) return;
  readMs = 0;
  setBriefRead(true);
  lv_obj_set_style_bg_color(readBtn, lv_color_hex(theme::TILE), 0);
  lv_obj_clear_flag(readText, LV_OBJ_FLAG_HIDDEN);
  lv_obj_add_flag(readTick, LV_OBJ_FLAG_HIDDEN);
}

// Call from loop(): picks up freshly fetched headlines.
void tick() {
  animateRead();
  static uint32_t agesMs = 0;   // keep "12 min ago" current
  if (millis() - agesMs > 30000) {
    agesMs = millis();
    xSemaphoreTake(lock, portMAX_DELAY);
    for (int k = 0; k < PER_SCREEN; k++)
      if (shownIdx[k] >= 0 && shownIdx[k] < (int)items.size()) {
        String a = ageText(items[shownIdx[k]].at);
        if (strcmp(a.c_str(), lv_label_get_text(slotAge[k]))) lv_label_set_text(slotAge[k], a.c_str());
      }
    xSemaphoreGive(lock);
  }
  if (detailOpen() && millis() - lastTouchMs > DETAIL_IDLE_CLOSE_MS) closeDetail();
  notify::Result r;
  while (xQueueReceive(notify::results, &r, 0) == pdTRUE) {   // from the background sender
    sending.erase(std::remove(sending.begin(), sending.end(), r.tag), sending.end());
    if (r.ok && !hideArticle(r.tag)) USBSerial.println("News: could not save the sent list");
    showToast(r.ok ? LV_SYMBOL_OK "  Sent to your phone" : LV_SYMBOL_WARNING "  Sending failed - try again");
  }
  if (briefOn && !briefReady()) { briefOn = false; render(); }   // a new day
  if (!dirty || detailOpen()) return;
  if (freshNews && lastTouchMs && millis() - lastTouchMs < 60000 && items.size()) return;   // don't move the list under your finger
  dirty = false;
  if (freshNews) { freshNews = false; rebuild(); }   // new articles go to the top
  else render();
  page->updatedMs = fetchedMs;
}

void statusJson(JsonObject o) {
  xSemaphoreTake(lock, portMAX_DELAY);
  o["items"] = items.size();
  JsonArray order = o["ages"].to<JsonArray>();   // every article's age, in list order
  for (auto &it : items) order.add(ageText(it.at) + " " + FEEDS[it.feed].name + (it.readAt ? " read" : it.seenAt ? " seen" : ""));
  o["unread"] = nUnread;
  o["new"] = nNew;
  o["archive"] = archive.size();
  o["saved_bytes"] = fsOk ? (int)fileSize : -1;
  o["hidden"] = hidden.size();
  o["offset"] = offset;
  o["flips"] = flips;
  o["taps_ignored"] = tapsIgnored;
  o["detail_open"] = detailOpen();
  o["detail_page"] = dPageIdx + 1;
  o["detail_pages"] = dPages;
  JsonArray fa = o["feeds"].to<JsonArray>();
  for (int f = 0; f < NFEEDS; f++) {
    JsonObject x = fa.add<JsonObject>();
    x["name"] = FEEDS[f].name;
    x["status"] = feedStatus[f].length() ? feedStatus[f] : "pending";
    x["count"] = feedCount[f];
  }
  JsonArray sh = o["showing"].to<JsonArray>();
  for (int k = 0; k < PER_SCREEN; k++) if (shownIdx[k] >= 0 && shownIdx[k] < (int)items.size()) sh.add(String(items[shownIdx[k]].title.c_str()) + "  [" + ageText(items[shownIdx[k]].at) + "]");
  xSemaphoreGive(lock);
}

void clicksJson(JsonArray a) {
  for (auto &c : clicks) {
    JsonObject x = a.add<JsonObject>();
    x["title"] = c.title;
    x["link"] = c.link;
    x["source"] = FEEDS[c.feed].name;
    x["at"] = (long)c.at;
  }
}

}  // namespace news
