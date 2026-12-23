// Minimal smoke test: proves compile, flash and USB serial work.
// Display/touch come next (they need Waveshare's pin/init code).
void setup() {
  Serial.begin(115200);
  delay(1500);
  Serial.printf("Hello from ESP32-S3! Flash: %u MB, PSRAM: %u bytes\n",
                ESP.getFlashChipSize() / (1024 * 1024), ESP.getPsramSize());
}
void loop() {
  Serial.printf("alive %lu s\n", millis() / 1000);
  delay(2000);
}
