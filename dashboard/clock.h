#pragma once
#include <time.h>

// The local time; false until the clock is set. Not getLocalTime(&t, 0): that one also
// fails now and then with a set clock, whenever a millisecond passes while it starts.
inline bool localNow(struct tm *t) {
  time_t now = time(nullptr);
  localtime_r(&now, t);
  return now > 1500000000;
}
