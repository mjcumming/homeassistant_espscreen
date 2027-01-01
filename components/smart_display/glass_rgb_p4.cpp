// An RGB panel on an ESP32-P4: more time for the refill of its bounce buffers.
//
// The panel reads the frame buffer through two bounce buffers in internal RAM, and an interrupt refills the one while
// the other goes out. ESPHome's mipi_rgb makes each ten lines, half a millisecond on an 800-pixel panel at 16 MHz, and
// a cache write-back holds the interrupts off for up to 0.6 ms (glass_dsi_refresh.cpp). One refill that comes too late
// loses its turn, and from then on every refill writes the buffer that is going out: the first line of each block is
// an old one, over the whole picture. On an ESP32-S3 the driver finds that at the next VBlank and starts its DMA again;
// on a P4 ESP-IDF has no such restart (esp_lcd_panel_rgb.c, RGB_LCD_NEEDS_SEPARATE_RESTART_LINK), so it stays until the
// screen restarts. Forty lines give a refill two milliseconds, for 128 KB of internal RAM on an 800-pixel panel.
//
// A hold of several milliseconds still gets past that, and a refill that never came leaves the picture a block further
// for good: seen on a wall on 2027-01-01, eighty lines over, its end wrapped round to its start. So every frame is
// checked and a feed that slipped starts again (slip_guard below).
//
// The wrap (-Wl,--wrap=esp_lcd_new_rgb_panel) is there only on a P4 with a mipi_rgb display (engine_build.py).
#include "esphome/core/defines.h"
#if defined(RGB_REFILL_P4)
#include <esp_attr.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_rgb.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include "window_glass.h"
#if defined(PICTURE_ENGINE_P4) && defined(SCREEN_PICTURES)
#include "glass.h"
#include "lvgl.h"  // LVGL's byte order for this display
#include "picture_engine.h"

// ---- A window of a picture past LVGL (window_glass.h) ----
namespace window_glass {
static esp_lcd_panel_handle_t panel = nullptr;
static int width = 0, height = 0;
static void *buffer = nullptr;
static picture_engine::Client client = nullptr;

static void made(esp_lcd_panel_handle_t handle, const esp_lcd_rgb_panel_config_t &config) {
  // A frame buffer of its own, one RGB565 pixel to every 16-bit word of the bus; anything else stays LVGL's alone.
  if (config.data_width != 16 || (config.bits_per_pixel != 0 && config.bits_per_pixel != 16) || config.flags.no_fb || config.num_fbs > 1) return;
  panel = handle;
  width = static_cast<int>(config.timings.h_res);
  height = static_cast<int>(config.timings.v_res);
}
bool ready() {
  if (!panel) return false;
  if (!buffer && esp_lcd_rgb_panel_get_frame_buffer(panel, 1, &buffer) != ESP_OK) buffer = nullptr;
  if (!client) client = picture_engine::client();
  return buffer && client;
}
bool copy(const uint16_t *pixels, int w, int rows, int from, int h, int x, int y) {
  if (!ready() || from < 0 || w <= 0 || h <= 0 || from + h > rows) return false;
  // A glass that hangs turned: the engine turns the lines on their way, as LVGL's own flushes are turned.
  const int turn = glass::turn();
  const glass::Rect at = glass::on_panel({x, y, w, h}, turn, width, height);
  if (at.x < 0 || at.y < 0 || at.x + at.w > width || at.y + at.h > height) return false;
  picture_engine::Block b;
  b.in = pixels;
  b.in_w = b.bw = w;
  b.in_rows = rows;
  b.by = from;
  b.bh = h;
  b.out = buffer;
  b.out_size = static_cast<size_t>(width) * height * 2;
  b.out_w = width;
  b.out_h = height;
  b.x = at.x;
  b.y = at.y;
  b.turn = turn;
#ifdef LV_COLOR_16_SWAP
  b.swap = LV_COLOR_16_SWAP;
#else
  b.swap = LV_COLOR_FORMAT_DEFAULT == LV_COLOR_FORMAT_RGB565_SWAPPED;
#endif
  glass::hold();  // a download's JPEG decode takes turns with it on the 2D-DMA (picture_engine::blit)
  const bool done = picture_engine::blit(client, b) == 0;
  glass::release();
  return done;
}
}  // namespace window_glass
#endif

// ---- A feed that slipped (see the top) ----
// From the start of a frame to the refill with the frame's last lines is always the same time: the porch and all lines
// but the two blocks that are ahead. Each refill that got lost makes it a block later. Once it was off SURE frames in a
// row, a task starts the panel's DMA again. It does so right after that last refill: the driver never sets its count of
// refills back on a P4, and there the count is even, so its first refill goes to the first buffer again.
namespace slip_guard {
static constexpr int SURE = 8;
static constexpr int64_t AT_ONCE_US = 700;  // a task that wakes later than this leaves it to the next frame
static esp_lcd_panel_handle_t panel = nullptr;
static TaskHandle_t task = nullptr;
static int earliest = 0, latest = 0;
static volatile int64_t started = 0, filled = 0;
static volatile int gap = 0, off = 0;
static volatile uint32_t slips = 0;

static bool IRAM_ATTR frame_started(esp_lcd_panel_handle_t, const esp_lcd_rgb_panel_event_data_t *, void *) {
  started = esp_timer_get_time();
  return false;
}
static bool IRAM_ATTR frame_filled(esp_lcd_panel_handle_t, const esp_lcd_rgb_panel_event_data_t *, void *) {
  filled = esp_timer_get_time();
  gap = static_cast<int>(filled - started);
  off = gap < earliest || gap > latest ? off + 1 : 0;
  BaseType_t woken = pdFALSE;
  if (off >= SURE) vTaskNotifyGiveFromISR(task, &woken);
  return woken == pdTRUE;
}
static void mend(void *) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    if (off < SURE || esp_timer_get_time() - filled > AT_ONCE_US) continue;
    const int was = gap;
    esp_lcd_panel_init(panel);
    off = 0;
    slips = slips + 1;
    ESP_LOGW("glass", "The picture had slipped (%d us, not %d to %d): started again, %u since boot", was, earliest, latest, (unsigned) slips);
  }
}
static void guard(esp_lcd_panel_handle_t made, const esp_lcd_rgb_panel_config_t &config) {
  const auto &t = config.timings;
  const int64_t line = t.hsync_pulse_width + t.hsync_back_porch + t.h_res + t.hsync_front_porch;  // in pixels
  const int block = config.bounce_buffer_size_px / t.h_res;
  if (block <= 0 || t.pclk_hz == 0) return;
  const auto us = [&](int lines) { return static_cast<int>(lines * line * 1000000 / t.pclk_hz); };
  const int due = us(t.vsync_back_porch + t.v_res - 2 * block);
  earliest = due - us(block) / 2;
  latest = due + us(block) * 3 / 4;  // the copy itself takes part of a block
  panel = made;
  if (xTaskCreate(mend, "slip_guard", 3072, nullptr, 18, &task) != pdPASS) return;
  esp_lcd_rgb_panel_event_callbacks_t calls{};
  calls.on_vsync = frame_started;
  calls.on_frame_buf_complete = frame_filled;
  if (esp_lcd_rgb_panel_register_event_callbacks(made, &calls, nullptr) != ESP_OK) ESP_LOGE("glass", "No watch over the picture");
}
}  // namespace slip_guard
// How often since boot, and the last frame's time in microseconds: for a sensor.
uint32_t rgb_p4_slips() { return slip_guard::slips; }
int rgb_p4_gap() { return slip_guard::gap; }

static constexpr size_t REFILL_LINES = 40;
static esp_err_t note(esp_err_t err, const esp_lcd_rgb_panel_config_t *config, esp_lcd_panel_handle_t *made) {
#if defined(PICTURE_ENGINE_P4) && defined(SCREEN_PICTURES)
  if (err == ESP_OK && made && config) window_glass::made(*made, *config);
#endif
  return err;
}

extern "C" esp_err_t __real_esp_lcd_new_rgb_panel(const esp_lcd_rgb_panel_config_t *config, esp_lcd_panel_handle_t *made);
extern "C" esp_err_t __wrap_esp_lcd_new_rgb_panel(const esp_lcd_rgb_panel_config_t *config, esp_lcd_panel_handle_t *made) {
  // The two buffers take turns, so a frame is an even number of them; a panel of another height keeps its own size.
  if (!config || config->bounce_buffer_size_px == 0 || config->timings.v_res % (2 * REFILL_LINES) != 0)
    return note(__real_esp_lcd_new_rgb_panel(config, made), config, made);
  esp_lcd_rgb_panel_config_t own = *config;
  own.bounce_buffer_size_px = config->timings.h_res * REFILL_LINES;
  const esp_err_t err = __real_esp_lcd_new_rgb_panel(&own, made);
  if (err == ESP_OK && made) slip_guard::guard(*made, own);
  return note(err, &own, made);
}
#endif
