#pragma once
// Small event log for finding out what happened (GET /events): why the board last
// restarted, when the screen went dark and why, Wi-Fi drops and calls.
// Kept in memory that survives a crash or watchdog restart (not a power cut).
#include "clock.h"
#include <Arduino.h>
#include <ArduinoJson.h>
#include <esp_system.h>
#include <esp_attr.h>
#include <stdarg.h>
#include <time.h>

namespace events {

const int N = 32, LEN = 72;
const uint32_t MAGIC = 0xD35C0001;
struct Log { uint32_t magic, next; char line[N][LEN]; };
RTC_NOINIT_ATTR Log store;

const char *restartReason() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:  return "power on (plugged in)";
    case ESP_RST_USB:      return "restart by USB (new firmware)";
    case ESP_RST_SW:       return "software restart";
    case ESP_RST_PANIC:    return "CRASH";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:      return "FROZE, restarted by watchdog";
    case ESP_RST_DEEPSLEEP: return "turned on with the button";
    case ESP_RST_BROWNOUT: return "POWER TOO WEAK (brownout)";
    default:               return "other";
  }
}

void add(const char *fmt, ...) {
  char msg[LEN - 12];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof msg, fmt, ap);
  va_end(ap);
  char *line = store.line[store.next % N];
  struct tm t;
  if (localNow(&t)) snprintf(line, LEN, "%02d:%02d:%02d %s", t.tm_hour, t.tm_min, t.tm_sec, msg);
  else snprintf(line, LEN, "+%lus %s", millis() / 1000, msg);
  store.next++;
}

void begin() {
  if (store.magic != MAGIC || esp_reset_reason() == ESP_RST_POWERON || store.next > 1000000) {
    memset(&store, 0, sizeof store);   // fresh after a power cut: the memory holds garbage
    store.magic = MAGIC;
  }
  add("start: %s", restartReason());
}

void json(JsonArray a) {
  uint32_t first = store.next > N ? store.next - N : 0;
  for (uint32_t i = first; i < store.next; i++) a.add(store.line[i % N]);
}

}  // namespace events
