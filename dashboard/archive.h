#pragma once
// The news archive: every article the feeds brought, with what happened to it
// (shown on screen, opened). Kept in PSRAM and saved to the flash file system,
// so neither old stories nor checkmarks are lost when the board restarts.
#include <Arduino.h>
#include <FFat.h>
#include <vector>
#include <algorithm>
#include <time.h>
#include "events.h"

// Immutable text in PSRAM; copies share one buffer. The counter sits in the same
// buffer (a shared_ptr would put 4 small blocks per article into the internal RAM
// that HTTPS needs).
struct PsStr {
  struct Buf { int refs; char s[1]; };
  Buf *b = nullptr;
  static portMUX_TYPE &mux() { static portMUX_TYPE m = portMUX_INITIALIZER_UNLOCKED; return m; }
  void take(Buf *x) { b = x; if (b) { portENTER_CRITICAL(&mux()); b->refs++; portEXIT_CRITICAL(&mux()); } }
  void drop() {
    if (!b) return;
    portENTER_CRITICAL(&mux()); int left = --b->refs; portEXIT_CRITICAL(&mux());
    if (!left) free(b);
    b = nullptr;
  }
  PsStr() {}
  PsStr(const String &s) : PsStr(s.c_str(), s.length()) {}
  PsStr(const char *s, size_t n) {
    b = (Buf *)ps_malloc(sizeof(Buf) + n);
    if (b) { b->refs = 1; memcpy(b->s, s, n); b->s[n] = 0; }
  }
  PsStr(const PsStr &o) { take(o.b); }
  PsStr(PsStr &&o) noexcept { b = o.b; o.b = nullptr; }
  PsStr &operator=(const PsStr &o) { if (b != o.b) { drop(); take(o.b); } return *this; }
  PsStr &operator=(PsStr &&o) noexcept { if (this != &o) { drop(); b = o.b; o.b = nullptr; } return *this; }
  ~PsStr() { drop(); }
  const char *c_str() const { return b ? b->s : ""; }
  size_t length() const { return b ? strlen(b->s) : 0; }
};

namespace news {

// at: when it was published. seenAt: when it had its time on screen. readAt: when it was opened.
// gone: no longer listed; only a stub without text, so the feed can't bring it back as new.
struct Item {
  PsStr title, desc, link, body;
  uint64_t key = 0;
  time_t at = 0;
  uint32_t seenAt = 0, readAt = 0;
  int score = 0;         // higher = more important within its source and day
  uint8_t feed = 0;
  bool gone = false;
  bool rich = false;     // body is the full text from the article's page, sent by the Mac
};

const long DAY = 86400;
const long FULL_S = 2 * DAY;         // everything from the last 2 days
const long WEEK_S = 7 * DAY;         // then the top WEEK_PER_DAY per source and day
const int WEEK_PER_DAY = 3;
const long MAX_AGE_S = 30 * DAY;     // then the top one per source and day, up to this age
const long SEEN_KEEP_S = 7 * DAY;    // shown but not opened: leaves the list after this
const long READ_KEEP_S = 3 * DAY;    // opened: stays at the bottom this long

std::vector<Item> archive;           // guarded by news::lock

bool clockOk() { return time(nullptr) > 1700000000; }

Item *find(uint64_t key) {
  for (auto &a : archive) if (a.key == key) return &a;
  return nullptr;
}

// Adds what a feed delivered; known articles only get their score and text line updated.
// Returns how many are new.
int merge(const std::vector<Item> &in) {
  int added = 0;
  for (auto &it : in) {
    if (Item *a = find(it.key)) {
      if (!a->gone && a->feed == it.feed && it.score > a->score) { a->score = it.score; a->desc = it.desc; }
      continue;
    }
    archive.push_back(it);
    if (!archive.back().at) archive.back().at = time(nullptr);
    added++;
  }
  return added;
}

// Best first: more important, then newer
bool better(const Item &a, const Item &b) { return a.score != b.score ? a.score > b.score : a.at > b.at; }

// Drops what is too old and thins out older days. Returns true if anything changed.
bool tidy() {
  if (!clockOk()) return false;
  long now = time(nullptr);
  size_t before = archive.size();
  archive.erase(std::remove_if(archive.begin(), archive.end(), [&](const Item &a) { return now - a.at > MAX_AGE_S + DAY; }), archive.end());
  bool changed = archive.size() != before;
  for (auto &a : archive) {
    if (a.gone) continue;
    bool drop = a.readAt ? now - (long)a.readAt > READ_KEEP_S
              : now - a.at > MAX_AGE_S || (a.seenAt && now - (long)a.seenAt > SEEN_KEEP_S);
    if (!drop && !a.readAt && now - a.at > FULL_S) {
      int ahead = 0;   // better ones of the same source and day
      for (auto &b : archive)
        if (&b != &a && !b.gone && b.feed == a.feed && b.at / DAY == a.at / DAY && (better(b, a) || (!better(a, b) && &b < &a))) ahead++;
      drop = ahead >= (now - a.at > WEEK_S ? 1 : WEEK_PER_DAY);
    }
    if (drop) { a.gone = true; a.title = a.desc = a.link = a.body = PsStr(); changed = true; }
  }
  return changed;
}

// The list as shown: not seen yet, then seen but not opened, then opened. Inside each
// part the last 24 hours come first, then the day before, and so on; within such a
// block the sources take turns, each with its most important story first.
void arrange(std::vector<Item> &out, int nFeeds, bool (*hidden)(uint64_t)) {
  out.clear();
  long now = clockOk() ? time(nullptr) : 0;
  if (!now) for (auto &a : archive) now = std::max(now, (long)a.at);
  const long until[] = { DAY, 2 * DAY, 4 * DAY, WEEK_S, 14 * DAY, LONG_MAX };
  std::vector<const Item *> live;
  live.reserve(archive.size() + 64);   // large enough to land in PSRAM
  for (auto &a : archive) if (!a.gone && !hidden(a.key)) live.push_back(&a);
  out.reserve(live.size() + 8);
  std::vector<const Item *> per, round;
  for (int part = 0; part < 3; part++) {
    long from = LONG_MIN;
    for (long to : until) {
      std::vector<std::vector<const Item *>> by(nFeeds);
      size_t most = 0;
      for (auto *a : live) {
        int p = a->readAt ? 2 : a->seenAt ? 1 : 0;
        long age = now - a->at;
        if (p == part && age >= from && age < to && a->feed < nFeeds) by[a->feed].push_back(a);
      }
      for (auto &v : by) {
        std::sort(v.begin(), v.end(), [](const Item *a, const Item *b) { return better(*a, *b); });
        most = std::max(most, v.size());
      }
      for (size_t k = 0; k < most; k++) {
        round.clear();
        for (auto &v : by) if (k < v.size()) round.push_back(v[k]);
        std::stable_sort(round.begin(), round.end(), [](const Item *a, const Item *b) { return a->at > b->at; });
        for (auto *a : round) out.push_back(*a);
      }
      from = to;
    }
  }
}

// ================= saving =================
// One file of records that is only appended to: whole articles, or just a changed
// state. Rewritten when it gets big. Only the news task touches it.
const char *FILE_NAME = "/news.bin", *FILE_NEW = "/news.new";
const size_t FILE_MAX = 1500000;
const uint32_t REC_MAGIC = 0x4E575331;   // "NWS1"
struct Rec {
  uint32_t magic, sum;
  uint64_t key;
  int64_t at;
  uint32_t seenAt, readAt;
  int32_t score;
  uint16_t len[4];       // title, desc, link, body
  uint8_t feed, gone, full, rich;
};
bool fsOk = false;
size_t fileSize = 0;
std::vector<uint64_t> unsavedText;   // the same, but with their text
std::vector<uint64_t> unsaved;   // articles to write again (guarded by news::lock)

uint32_t sumOf(const Rec &r, const uint8_t *text, size_t n) {
  Rec c = r; c.sum = 0;
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < sizeof c; i++) h = (h ^ ((uint8_t *)&c)[i]) * 16777619u;
  for (size_t i = 0; i < n; i++) h = (h ^ text[i]) * 16777619u;
  return h;
}

bool writeRec(File &f, const Item &a, bool full) {
  static uint8_t *buf = (uint8_t *)ps_malloc(sizeof(Rec) + 4 * 4096);
  if (!buf) return false;
  Rec r = {};
  r.magic = REC_MAGIC; r.key = a.key; r.at = a.at; r.seenAt = a.seenAt; r.readAt = a.readAt;
  r.score = a.score; r.feed = a.feed; r.gone = a.gone; r.full = full; r.rich = a.rich;
  size_t n = 0;
  if (full) {
    const PsStr *t[4] = { &a.title, &a.desc, &a.link, &a.body };
    for (int i = 0; i < 4; i++) {
      r.len[i] = std::min(t[i]->length(), (size_t)4096);
      memcpy(buf + sizeof r + n, t[i]->c_str(), r.len[i]);
      n += r.len[i];
    }
  }
  r.sum = sumOf(r, buf + sizeof r, n);
  memcpy(buf, &r, sizeof r);
  return f.write(buf, sizeof r + n) == sizeof r + n;
}

// Writes the whole archive to a new file, then swaps it in
bool rewriteFile(const std::vector<Item> &all) {
  File f = FFat.open(FILE_NEW, "w");
  if (!f) return false;
  bool ok = true;
  for (auto &a : all) ok = ok && writeRec(f, a, true);
  fileSize = f.size();
  f.close();
  if (!ok) { FFat.remove(FILE_NEW); return false; }
  FFat.remove(FILE_NAME);
  return FFat.rename(FILE_NEW, FILE_NAME);
}

void mountStorage() {   // takes a while the first time, when it formats; call without the lock
  fsOk = FFat.begin(true, "/ffat", 3);
  if (!fsOk) events::add("news: storage not available");
}

void loadArchive() {
  if (!fsOk) return;
  if (!FFat.exists(FILE_NAME) && FFat.exists(FILE_NEW)) FFat.rename(FILE_NEW, FILE_NAME);
  if (!FFat.exists(FILE_NAME)) return;
  File f = FFat.open(FILE_NAME, "r");
  if (!f) return;
  fileSize = f.size();
  uint8_t *buf = (uint8_t *)ps_malloc(4 * 4096 + 4);
  bool damaged = false;
  while (buf && f.available() > 0) {
    Rec r;
    size_t n = 0;
    if (f.read((uint8_t *)&r, sizeof r) != sizeof r || r.magic != REC_MAGIC) { damaged = true; break; }
    for (uint16_t l : r.len) n += l;
    if (n > 4 * 4096 || (n && f.read(buf, n) != n) || sumOf(r, buf, n) != r.sum) { damaged = true; break; }
    Item *a = find(r.key);
    if (!a) {
      if (!r.full) continue;
      archive.push_back(Item());
      a = &archive.back();
      a->key = r.key;
    }
    a->at = r.at; a->seenAt = r.seenAt; a->readAt = r.readAt; a->score = r.score; a->feed = r.feed; a->gone = r.gone; a->rich = r.rich;
    if (r.full) {
      PsStr *t[4] = { &a->title, &a->desc, &a->link, &a->body };
      const char *p = (const char *)buf;
      for (int i = 0; i < 4; i++) { *t[i] = r.len[i] ? PsStr(p, r.len[i]) : PsStr(); p += r.len[i]; }
    }
    if (a->gone) a->title = a->desc = a->link = a->body = PsStr();
  }
  free(buf);
  f.close();
  if (damaged) { events::add("news: storage repaired"); rewriteFile(archive); }   // e.g. unplugged while writing
}

}  // namespace news
