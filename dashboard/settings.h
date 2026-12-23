#pragma once
// The kinds of things config.h can hold, and a check that it makes sense.
#include <stddef.h>

namespace config {

struct Place { const char *name; const char *place; float lat, lon; };

// OPENLIGADB: leagues of openligadb.de by their short name ("bl1", "bl2", "bl3").
// PREMIER_LEAGUE: the official Fantasy Premier League data; needs no short name.
enum Source { OPENLIGADB, PREMIER_LEAGUE };
struct League { const char *title; Source source; const char *id; };

// One club with a view of its own (its next 5 games). name: how the league's data calls it,
// or a part of that; "" for no such view. A logo is optional: make logo IMG=picture.png
struct Team { const char *title; const char *name; };

// site: how the links of this source begin. Anything else in the feed is skipped, and stored
// articles find their source by it, so feeds can be added or removed freely.
// descTag: which element holds a useful description.
// hn: Hacker News descriptions are only links/points, so show "domain • points" instead.
// ranked: the feed lists its top stories first; keep that order instead of newest first.
struct Feed { const char *name; const char *url; const char *site; const char *descTag; bool hn; bool ranked = false; };

}  // namespace config

#if __has_include("config.h")
#include "config.h"
#else
#error "Copy dashboard/config.example.h to dashboard/config.h first (make setup does it)"
#endif

namespace config {
// Counts the filled-in lines; an empty one ({} or "") ends the list
constexpr const char *key(const char *s) { return s; }
constexpr const char *key(const League &l) { return l.title; }
constexpr const char *key(const Feed &f) { return f.name; }
template <typename T, size_t N> constexpr int count(const T (&list)[N]) {
  int n = 0;
  while (n < (int)N && key(list[n]) && *key(list[n])) n++;
  return n;
}
static_assert(count(LEAGUES) <= 4, "config.h: at most 4 football leagues");
static_assert(count(FEEDS) <= 12, "config.h: at most 12 news feeds");
static_assert(ROTATE_SECONDS >= 5, "config.h: ROTATE_SECONDS must be 5 or more");
}  // namespace config
