#pragma once
// Football results, fixtures and tables, without any display code, so it also builds on a
// computer (tests/football_test.cpp).
#include <ArduinoJson.h>
#include <algorithm>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <vector>

namespace football {

struct Team { int id; char name[24]; int played, points, goals, against; };
struct Match { int round; time_t at; int home, away, hs, as; bool done; };   // home, away: index in teams
struct League {
  std::vector<Team> teams;       // in table order after finish()
  std::vector<Match> matches;    // by kick-off time
};

// "2026-12-26T12:30:00Z" (UTC) -> seconds; 0 if it can't be read
inline time_t parseUtc(const char *s) {
  int y, m, d, hh, mm;
  if (!s || sscanf(s, "%d-%d-%dT%d:%d", &y, &m, &d, &hh, &mm) != 5) return 0;
  y -= m <= 2;
  long era = y / 400, yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  long days = era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
  return (time_t)days * 86400 + hh * 3600 + mm * 60;
}

inline int teamIndex(League &l, int id) {
  for (size_t i = 0; i < l.teams.size(); i++) if (l.teams[i].id == id) return i;
  Team t = {};
  t.id = id;
  l.teams.push_back(t);
  return l.teams.size() - 1;
}

inline void setName(Team &t, const char *n) { if (n) snprintf(t.name, sizeof t.name, "%s", n); }

inline void openLigaFilter(JsonDocument &f) {
  JsonObject m = f.add<JsonObject>();
  m["matchDateTimeUTC"] = m["matchIsFinished"] = m["group"]["groupOrderID"] = true;
  for (const char *t : { "team1", "team2" }) m[t]["teamId"] = m[t]["shortName"] = m[t]["teamName"] = true;
  JsonObject r = m["matchResults"].add<JsonObject>();
  r["resultTypeID"] = r["pointsTeam1"] = r["pointsTeam2"] = true;
}

inline void readOpenLiga(JsonDocument &doc, League &l) {
  for (JsonObject o : doc.as<JsonArray>()) {
    Match m = {};
    m.round = o["group"]["groupOrderID"];
    m.at = parseUtc(o["matchDateTimeUTC"]);
    int side[2];
    for (int i = 0; i < 2; i++) {
      JsonObject t = o[i ? "team2" : "team1"];
      side[i] = teamIndex(l, t["teamId"]);
      const char *s = t["shortName"] | "";
      if (!strcmp(s, "S04")) s = "Schalke";
      setName(l.teams[side[i]], *s ? s : (t["teamName"] | "?"));
    }
    m.home = side[0]; m.away = side[1];
    if (o["matchIsFinished"] | false)
      for (JsonObject r : o["matchResults"].as<JsonArray>())
        if ((r["resultTypeID"] | 0) == 2) { m.hs = r["pointsTeam1"]; m.as = r["pointsTeam2"]; m.done = true; }   // 2: final score
    if (m.at) l.matches.push_back(m);
  }
}

inline void premierFilter(JsonDocument &f) {
  JsonObject m = f.add<JsonObject>();
  for (const char *k : { "event", "kickoff_time", "finished", "finished_provisional", "team_h", "team_a", "team_h_score", "team_a_score" }) m[k] = true;
}

inline void readPremier(JsonDocument &doc, League &l) {
  for (JsonObject o : doc.as<JsonArray>()) {
    Match m = {};
    m.round = o["event"] | 0;
    m.at = parseUtc(o["kickoff_time"]);
    m.home = teamIndex(l, o["team_h"]);   // also without a date (postponed), so every team is in the table
    m.away = teamIndex(l, o["team_a"]);
    m.done = ((o["finished"] | false) || (o["finished_provisional"] | false)) && !o["team_h_score"].isNull();
    m.hs = o["team_h_score"] | 0; m.as = o["team_a_score"] | 0;
    if (m.at) l.matches.push_back(m);
  }
}

// Counts the table from the results (points taken away by a league aren't known here)
inline void finish(League &l) {
  for (auto &t : l.teams) t.played = t.points = t.goals = t.against = 0;
  for (auto &m : l.matches) {
    if (!m.done) continue;
    Team &h = l.teams[m.home], &a = l.teams[m.away];
    h.played++; a.played++;
    h.goals += m.hs; h.against += m.as; a.goals += m.as; a.against += m.hs;
    h.points += m.hs > m.as ? 3 : m.hs == m.as; a.points += m.as > m.hs ? 3 : m.hs == m.as;
  }
  std::vector<int> order(l.teams.size()), place(l.teams.size());
  for (size_t i = 0; i < order.size(); i++) order[i] = i;
  std::sort(order.begin(), order.end(), [&](int x, int y) {
    const Team &a = l.teams[x], &b = l.teams[y];
    if (a.points != b.points) return a.points > b.points;
    if (a.goals - a.against != b.goals - b.against) return a.goals - a.against > b.goals - b.against;
    if (a.goals != b.goals) return a.goals > b.goals;
    return strcmp(a.name, b.name) < 0;
  });
  std::vector<Team> sorted;
  for (size_t i = 0; i < order.size(); i++) { sorted.push_back(l.teams[order[i]]); place[order[i]] = i; }
  l.teams.swap(sorted);
  for (auto &m : l.matches) { m.home = place[m.home]; m.away = place[m.away]; }
  std::stable_sort(l.matches.begin(), l.matches.end(), [](const Match &a, const Match &b) { return a.at < b.at; });
}

// The next games, one round's worth. One that has started stays until it is finished (at most 3 hours).
inline std::vector<Match> upcoming(const League &l, time_t now) {
  std::vector<Match> out;
  for (auto &m : l.matches) if (!m.done && m.at > now - 3 * 3600 && out.size() < l.teams.size() / 2) out.push_back(m);
  return out;
}

// The next games of one team (its index)
inline std::vector<Match> teamGames(const League &l, int team, time_t now, size_t most) {
  std::vector<Match> out;
  for (auto &m : l.matches) if ((m.home == team || m.away == team) && !m.done && m.at > now - 3 * 3600 && out.size() < most) out.push_back(m);
  return out;
}

// The latest round of which at least half is played; its finished games
inline std::vector<Match> results(const League &l, int &round) {
  round = 0;
  for (auto &m : l.matches) {
    if (m.round <= round || !m.done) continue;
    size_t n = 0;
    for (auto &o : l.matches) n += o.round == m.round && o.done;
    if (n * 4 >= l.teams.size()) round = m.round;
  }
  std::vector<Match> out;
  for (auto &m : l.matches) if (round && m.round == round && m.done) out.push_back(m);
  return out;
}

// Is a game on, about to start or just over?
inline bool matchTime(const League &l, time_t now) {
  for (auto &m : l.matches) if (m.at < now + 1800 && m.at > now - 4 * 3600) return true;
  return false;
}

// Midnight (local time) of the day that t is in, or of a day after it
inline time_t dayStart(time_t t, int later = 0) {
  struct tm d;
  localtime_r(&t, &d);
  d.tm_mday += later;
  d.tm_hour = d.tm_min = d.tm_sec = 0;
  d.tm_isdst = -1;
  return mktime(&d);
}

// Is there a game today? The day's results still count until noon of the next day.
inline bool matchDay(const League &l, time_t now) {
  time_t from = dayStart(now - 12 * 3600), to = dayStart(now, 1);
  for (auto &m : l.matches) if (m.at >= from && m.at < to) return true;
  return false;
}

}  // namespace football
