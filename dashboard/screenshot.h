#pragma once
// GET /screenshot.bmp -> the current screen as a 16-bit BMP (for design work).
#include <WebServer.h>
#include <Arduino_GFX_Library.h>
#include <lwip/sockets.h>

namespace screenshot {

inline void put16(uint8_t *p, uint16_t v) { p[0] = v; p[1] = v >> 8; }
inline void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = v >> (8 * i); }

void send(WebServer &server, Arduino_RGB_Display *gfx) {
  const int W = 480, H = 480;
  uint16_t *fb = gfx->getFramebuffer();
  if (!fb) { server.send(500, "text/plain", "no framebuffer"); return; }

  const uint32_t hdr = 14 + 40 + 12, img = W * H * 2;
  uint8_t h[hdr] = {};
  h[0] = 'B'; h[1] = 'M';
  put32(h + 2, hdr + img); put32(h + 10, hdr);
  put32(h + 14, 40); put32(h + 18, W); put32(h + 22, H);   // positive height = bottom-up rows
  put16(h + 26, 1); put16(h + 28, 16); put32(h + 30, 3);    // BI_BITFIELDS
  put32(h + 34, img);
  put32(h + 54, 0xF800); put32(h + 58, 0x07E0); put32(h + 62, 0x001F);   // RGB565 masks

  server.setContentLength(hdr + img);
  server.send(200, "image/bmp", "");
  server.sendContent((const char *)h, hdr);

  // The panel is rotated 180°: the screen's bottom row is framebuffer row 0, mirrored.
  static uint16_t row[W];
  uint32_t t0 = millis();
  for (int y = 0; y < H; y++) {
    if (y % 60 == 0) feedLoopWDT();   // a screenshot takes a few seconds
    // On bad Wi-Fi give up instead of blocking the board until its watchdog restarts it
    int fd = server.client().fd();
    fd_set w;
    FD_ZERO(&w);
    if (fd >= 0) FD_SET(fd, &w);
    timeval wait = { 1, 500000 };
    if (fd < 0 || millis() - t0 > 8000 || select(fd + 1, NULL, &w, NULL, &wait) <= 0) { server.client().stop(); return; }
    const uint16_t *src = fb + y * W;
    for (int x = 0; x < W; x++) row[x] = src[W - 1 - x];
    server.sendContent((const char *)row, W * 2);
  }
}

}  // namespace screenshot
