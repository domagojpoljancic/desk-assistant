#pragma once
// Push notifications to your phone via ntfy (https://ntfy.sh).
// Messages are queued and sent from a background task so the UI never blocks.
// tlsLock makes sure only one HTTPS connection runs at a time (internal RAM is tight).
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include "secrets.h"
#include "HWCDC.h"
extern HWCDC USBSerial;

#ifndef NTFY_TOPIC
#define NTFY_TOPIC ""
#endif

namespace notify {

// tag: handed back in the Result. job: run this function instead of sending a message.
struct Msg { String title, body, link; uint64_t tag; void (*job)(); };
struct Result { uint64_t tag; bool ok; };

SemaphoreHandle_t tlsLock;          // shared with the news fetcher
QueueHandle_t queue;
QueueHandle_t results;              // one Result per message, read by the UI
String lastStatus = "nothing sent yet";

bool enabled() { return NTFY_TOPIC[0] != 0; }

bool post(const Msg &m, String &status) {
  NetworkClientSecure client;
  client.useBuiltinCACertBundle();
  HTTPClient http;
  http.setTimeout(10000);
  if (!http.begin(client, String("https://ntfy.sh/") + NTFY_TOPIC)) { status = "begin failed"; return false; }
  http.addHeader("Title", m.title);
  if (m.link.length()) {
    http.addHeader("Click", m.link);                              // tap the notification -> open article
    http.addHeader("Actions", "view, Open article, " + m.link);  // plus an explicit button
  }
  http.addHeader("Tags", "newspaper");
  int code = http.POST(m.body);
  http.end();
  status = code == 200 ? "sent" : (code < 0 ? http.errorToString(code) : "HTTP " + String(code));
  return code == 200;
}

void taskFn(void *) {
  for (;;) {
    Msg *m;
    if (xQueueReceive(queue, &m, portMAX_DELAY) != pdTRUE) continue;
    if (m->job) { m->job(); delete m; continue; }
    bool ok = false;
    String status;
    for (int attempt = 0; attempt < 2 && !ok; attempt++) {
      if (attempt) delay(2000);
      xSemaphoreTake(tlsLock, portMAX_DELAY);
      ok = post(*m, status);
      xSemaphoreGive(tlsLock);
    }
    USBSerial.printf("ntfy: %s (%s)\n", status.c_str(), m->title.c_str());
    lastStatus = status;
    Result r{ m->tag, ok };
    xQueueSend(results, &r, portMAX_DELAY);
    delete m;
  }
}

void begin() {
  tlsLock = xSemaphoreCreateMutex();
  queue = xQueueCreate(8, sizeof(Msg *));
  results = xQueueCreate(8, sizeof(Result));
  xTaskCreatePinnedToCore(taskFn, "notify", 8192, NULL, 1, NULL, 0);
}

// Returns false if the queue is full or ntfy isn't configured.
bool send(const String &title, const String &body, const String &link, uint64_t tag) {
  if (!enabled()) return false;
  Msg *m = new Msg{ title, body, link, tag, nullptr };
  if (xQueueSend(queue, &m, 0) != pdTRUE) { delete m; return false; }
  return true;
}

// Runs a slow function (e.g. a download) in this task, so it needs no stack of its
// own: internal RAM must keep one big free block for HTTPS.
bool runInBackground(void (*job)()) {
  Msg *m = new Msg{ "", "", "", 0, job };
  if (xQueueSend(queue, &m, 0) != pdTRUE) { delete m; return false; }
  return true;
}

}  // namespace notify
