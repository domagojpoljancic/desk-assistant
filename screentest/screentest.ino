// Screen test without Wi-Fi or dashboard: red, green, blue, white, 2 s each, then dark for 1 s.
// Load: make build upload SKETCH=screentest    Back: make build upload
#include <Arduino_GFX_Library.h>
#include <Wire.h>
#include "../dashboard/displaychip.h"

Arduino_DataBus *bus = new Arduino_SWSPI(GFX_NOT_DEFINED, 42, 2, 1, GFX_NOT_DEFINED);
Arduino_ESP32RGBPanel *rgbpanel = new Arduino_ESP32RGBPanel(
  40, 39, 38, 41, 46, 3, 8, 18, 17, 14, 13, 12, 11, 10, 9, 5, 45, 48, 47, 21,
  1, 10, 8, 50, 1, 10, 8, 20);
Arduino_RGB_Display *gfx = new Arduino_RGB_Display(
  480, 480, rgbpanel, 2, true,
  bus, GFX_NOT_DEFINED, st7701_type1_init_operations, sizeof(st7701_type1_init_operations));
bool power, panelOk;

void setup() {
  Serial.begin(115200);
  Serial.setTxTimeoutMs(0);
  power = displaychip::begin();
  panelOk = gfx->begin();
}

void loop() {
  bool light = displaychip::light(100);
  for (uint16_t c : {0xF800, 0x07E0, 0x001F, 0xFFFF}) { gfx->fillScreen(c); delay(2000); }
  Serial.printf("power chip %d, panel %d, light %d, still powered %d\n", power, panelOk, light, displaychip::powered());
  displaychip::light(0);
  delay(1000);
}
