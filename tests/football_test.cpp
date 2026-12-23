// Checks football_data.h on a computer against saved downloads:
//   c++ -std=c++17 -I<ArduinoJson>/src -Idashboard tests/football_test.cpp -o /tmp/ft && /tmp/ft <folder with bl_all, fpl_fix> <unix time>
#include <fstream>
#include <iostream>
#include "football_data.h"
using namespace football;
int main(int, char **v) {
  tzset();   // times are shown in this computer's zone
  time_t now = atol(v[2]);
  for (int k = 0; k < 2; k++) {
    std::ifstream in(std::string(v[1]) + (k ? "/fpl_fix" : "/bl_all"));
    JsonDocument f, d;
    if (k) premierFilter(f); else openLigaFilter(f);
    auto e = deserializeJson(d, in, DeserializationOption::Filter(f));
    League l;
    if (k) readPremier(d, l); else readOpenLiga(d, l);
    if (k) for (auto &t : l.teams) snprintf(t.name, sizeof t.name, "#%d", t.id);
    finish(l);
    std::cout << "== " << (k ? "PL " : "BL ") << e.c_str() << " teams " << l.teams.size() << " matches " << l.matches.size() << " live " << matchTime(l, now) << "\n";
    int p = 0, r;
    for (auto &t : l.teams) std::cout << ++p << " " << t.name << " " << t.played << " " << t.goals - t.against << " " << t.points << "; ";
    auto show = [&](std::vector<Match> x) { for (auto &m : x) { char b[32]; strftime(b, 32, "%a %d.%m. %H:%M", localtime(&m.at)); std::cout << "  [" << m.round << "] " << b << " " << l.teams[m.home].name << " " << m.hs << ":" << m.as << " " << l.teams[m.away].name << "\n"; } };
    std::cout << "\nnext\n"; show(upcoming(l, now));
    auto x = results(l, r); std::cout << "results round " << r << "\n"; show(x);
  }
}
