#pragma once
// Keeps the picture in place. The panel is fed from two alternating 40-row buffers,
// refilled in an interrupt. While the board writes to flash that interrupt can't run;
// if it misses a turn, ESP-IDF 5.5 goes on filling the wrong buffer: the whole picture
// stays 40 rows off, with one strip both at the top and at the bottom. So before every
// frame this checks the driver's counters and starts them afresh if a turn was missed.
#include <Arduino_GFX_Library.h>
#include <esp_lcd_panel_rgb.h>

namespace panel {

// The driver's private fields (esp_rgb_panel_t in the core's prebuilt ESP-IDF 5.5.5)
const int AT_FB_SIZE = 132, AT_BB_SIZE = 136, AT_POS = 0x124, AT_TURNS = 0x128;
const int BLOCK_PX = 480 * 40;

volatile uint32_t frames = 0, repaired = 0;   // GET /perf
volatile int sawPos = 0, sawTurns = 0;         // what the last frame ended with
bool active = false;
esp_lcd_panel_handle_t handle = nullptr;

inline volatile int &field(esp_lcd_panel_handle_t p, int at) { return *(volatile int *)((uint8_t *)p + at); }

bool IRAM_ATTR onVsync(esp_lcd_panel_handle_t p, const esp_lcd_rgb_panel_event_data_t *, void *) {
  frames++;
  sawPos = field(p, AT_POS) / BLOCK_PX;
  sawTurns = field(p, AT_TURNS);
  // In step: both buffers hold the first two blocks, and an even number of turns is done
  if (field(p, AT_POS) != 2 * BLOCK_PX || (field(p, AT_TURNS) & 1)) {
    field(p, AT_POS) = 0;      // the driver refills both buffers right after this
    field(p, AT_TURNS) = 0;
    repaired++;
  }
  return false;
}

// The library keeps the panel's handle private
template <typename Tag, typename Tag::type M> struct Open { friend typename Tag::type get(Tag) { return M; } };
struct HandleTag { typedef esp_lcd_panel_handle_t Arduino_ESP32RGBPanel::*type; friend type get(HandleTag); };
template struct Open<HandleTag, &Arduino_ESP32RGBPanel::_panel_handle>;

void begin(Arduino_ESP32RGBPanel *rgb) {
  handle = rgb->*get(HandleTag());
  // Another core version may lay the fields out differently: then leave the driver alone
  if (!handle || field(handle, AT_FB_SIZE) != 480 * 480 * 2 || field(handle, AT_BB_SIZE) != BLOCK_PX * 2) return;
  esp_lcd_rgb_panel_event_callbacks_t cb = {};
  cb.on_vsync = onVsync;
  active = esp_lcd_rgb_panel_register_event_callbacks(handle, &cb, NULL) == ESP_OK;
}

// POST /test/shift: skip one turn on purpose, as a flash write can
void testShift() { if (active) field(handle, AT_TURNS) = field(handle, AT_TURNS) + 1; }

}  // namespace panel
