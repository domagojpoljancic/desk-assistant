#pragma once
// Your settings. Copy this file to config.h and change that one; config.h is git-ignored.
// Changes take effect after "make build" and "make upload".
// Nothing personal is filled in here: what you leave empty is simply not shown.

namespace config {

// ---- Basics ----
const char HOSTNAME[] = "dashboard";          // http://dashboard.local
// Your time zone as a POSIX rule; list: https://github.com/nayarsystems/posix_tz_db/blob/master/zones.csv
const char TIMEZONE[] = "UTC0";
const int ROTATE_SECONDS = 15;                // how long each page stays
const int PAUSE_AFTER_TOUCH_SECONDS = 30;     // no page change for this long after a touch

// ---- Pages, in this order. Leave out what you don't want ----
// claude, sessions, calendar need the Mac script; news and football don't.
// Weather isn't listed: it opens from the temperature button.
const char *const PAGES[] = { "claude", "sessions", "calendar", "news", "football" };

// ---- Screen off ----
// Dark between these times, as "hh:mm". Used until other hours are set with POST /night. Empty: never
const char NIGHT_FROM[] = "", NIGHT_TO[] = "";
// Dark when the Mac hasn't been heard for this long. 0: never (use this without the Mac script)
const int MAC_AWAY_MINUTES = 0;

// ---- Weather ----
// The first city: { "short name", "name, country", latitude, longitude }. Or leave it empty and
// add cities with POST /weather; they are saved on the display, and then that list counts.
const Place HOME = { "", "", 0, 0 };

// ---- Football: up to 4 leagues, one line each ----
//   { "title on the page", OPENLIGADB, "short name of the league at openligadb.de" },
//   { "title on the page", PREMIER_LEAGUE, "" },
constexpr League LEAGUES[] = {
  {},
};
// One club with a view of its own (its next 5 games), from the leagues above:
// { "title on the page", "name of the club in the league's data" }
const Team TEAM = { "", "" };

// ---- News: up to 12 RSS or Atom feeds, one line each; the fields are explained in settings.h ----
//   { "NAME", "https://address/of/the/feed.xml", "https://how.its.article.links/begin/", "description", false },
constexpr Feed FEEDS[] = {
  {},
};
// Entries in these feed categories are skipped (advertising, politics, ...)
const char *const SKIP_CATEGORIES[] = { "" };

}  // namespace config
