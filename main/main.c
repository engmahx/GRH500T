/**
 * ESP32-P4 JPEG Slideshow + MJPEG Video — Immediate Mode GUI
 *
 * ARCHITECTURE
 * ┌─────────────────────────────────────────────────────────────────┐
 * │  Core 0: prefetch_task (prio 6)                                 │
 * │    • Receives PREFETCH_TRIGGER_BIT                              │
 * │    • MODE_SLIDESHOW: decodes next JPEG photo  → s_prefetch_buf  │
 * │    • MODE_VIDEO    : reads+decodes next AVI frame               │
 * │    • Signals PREFETCH_READY_BIT when done                       │
 * ├─────────────────────────────────────────────────────────────────┤
 * │  Core 1: gui_task (prio 5) — fixed 15 fps IMGUI loop           │
 * │    1. poll_input()   — touch → fire button callbacks            │
 * │    2. update()       — wait PREFETCH_READY, swap buffers,       │
 * │                        trigger next PREFETCH_TRIGGER            │
 * │    3. render()       — composite widgets into s_frame_buf       │
 * │    4. present()      — draw_bitmap to panel                     │
 * └─────────────────────────────────────────────────────────────────┘
 *
 * Adding a widget = add a composite_xxx() call in step 3.
 * Modes switch cleanly: prefetch_task reads s_mode atomically each
 * time it wakes, so no extra signalling is needed for mode changes.
 */

#include <dirent.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>


#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"


#include "avi_player.h"
#include "bsp/display.h"
#include "bsp/esp-bsp.h"
#include "bsp/touch.h"
#include "driver/jpeg_decode.h"
#include "esp_lcd_panel_ops.h"
#include "font_mono24.h"
#include "font_mono32.h"
#include "font_playfair24.h"
#include "font_playfair32.h"
#include "font_roboto24.h"
#include "font_roboto32.h"
#include "gui_font.h"
#include "sdcard.h"


static const char *TAG = "GUI";

// ── Display
// ───────────────────────────────────────────────────────────────────
#define DISPLAY_W BSP_LCD_H_RES
#define DISPLAY_H BSP_LCD_V_RES
#define FRAME_MS 67 // render loop period: ~15 fps

// ── Slideshow
// ─────────────────────────────────────────────────────────────────
#define PHOTOS_DIR "/sdcard/photos"
#define MAX_PHOTOS 256
#define JPEG_BUF_SIZE (512 * 1024) // max compressed JPEG / AVI frame size

// ── Video
// ─────────────────────────────────────────────────────────────────────
#define VIDEO_PATH "/sdcard/vid/bk.avi"

// ── Button widget
// ─────────────────────────────────────────────────────────────
#define BTN_RELEASED_PATH "/sdcard/btns/released.jpg"
#define BTN_PRESSED_PATH "/sdcard/btns/pressed.jpg"
#define BTN_W 256
#define BTN_H 256
// Four buttons: two rows of two near the bottom of the 800×1280 screen
#define BTN1_X 20 // Play
#define BTN1_Y 1000
#define BTN2_X 290 // Stop
#define BTN2_Y 1000
#define BTN3_X 20 // Font
#define BTN3_Y 740
#define BTN4_X 290 // Size
#define BTN4_Y 740

// ── Prefetch pipeline event bits
// ──────────────────────────────────────────────
#define PREFETCH_READY_BIT BIT0   // prefetch_task → gui_task: frame ready
#define PREFETCH_TRIGGER_BIT BIT1 // gui_task → prefetch_task: decode next

// ── Global handles
// ────────────────────────────────────────────────────────────
static esp_lcd_panel_handle_t s_panel = NULL;
static esp_lcd_touch_handle_t s_touch = NULL;
static jpeg_decoder_handle_t s_jpeg = NULL;
static EventGroupHandle_t s_evg = NULL;

// ── Frame buffers (double-buffered in SPIRAM)
// ───────────────────────────────── s_frame_buf    = being displayed /
// composited into by gui_task  (Core 1) s_prefetch_buf = being decoded into by
// prefetch_task            (Core 0) Pointers are swapped atomically in gui_task
// after PREFETCH_READY.
static uint8_t *s_frame_buf = NULL;
static uint8_t *s_prefetch_buf = NULL;
static uint8_t *s_jpeg_in_buf = NULL; // compressed JPEG/AVI data (Core 0 only)

// ── Slideshow state
// ───────────────────────────────────────────────────────────
static char *s_photos[MAX_PHOTOS];
static int s_photo_count = 0;
static int s_current_idx = 0;
static int s_prefetch_idx = 0;

// ── Mode
// ──────────────────────────────────────────────────────────────────────
typedef enum { MODE_SLIDESHOW, MODE_VIDEO } gui_mode_t;
static volatile gui_mode_t s_mode = MODE_SLIDESHOW; // read by both cores
static avi_handle_t s_avi = {0};

// ── Button widget
// ─────────────────────────────────────────────────────────────
typedef void (*btn_callback_t)(void);

typedef struct {
  int x, y;                // top-left on screen
  int w, h;                // size in pixels
  uint8_t *img_released;   // RGB565 image — normal state
  uint8_t *img_pressed;    // RGB565 image — pressed state
  bool pressed;            // true while finger is inside
  const char *label;       // centered text (may be NULL)
  btn_callback_t on_press; // fired once on rising-edge touch (may be NULL)
} gui_btn_t;

#define NUM_BTNS 4
static gui_btn_t s_btns[NUM_BTNS];
static uint8_t *s_btn_released = NULL;
static uint8_t *s_btn_pressed_img = NULL;

// ── Font cycling
// ──────────────────────────────────────────────────────────────
#define NUM_FONTS 3
#define NUM_SIZES 2

static const char *s_font_names[NUM_FONTS] = {"Roboto", "Mono", "Playfair"};
static const char *s_size_names[NUM_SIZES] = {"24px", "32px"};
static const gui_font_t *s_font_table[NUM_FONTS][NUM_SIZES];
static int s_font_idx = 0;
static int s_size_idx = 0;

static inline const gui_font_t *current_font(void) {
  return s_font_table[s_font_idx][s_size_idx];
}

// ── Button callbacks
// ──────────────────────────────────────────────────────────

static void start_video(void) {
  if (s_mode == MODE_VIDEO)
    return;
  if (!avi_open(&s_avi, VIDEO_PATH)) {
    ESP_LOGW(TAG, "Video: cannot open %s", VIDEO_PATH);
    return;
  }
  // Switch mode — prefetch_task will pick this up on its next wake
  s_mode = MODE_VIDEO;
  ESP_LOGI(TAG, "Video: started");
}

static void stop_video(void) {
  if (s_mode == MODE_SLIDESHOW)
    return;
  avi_close(&s_avi);
  s_mode = MODE_SLIDESHOW;
  // Re-prime the pipeline: next prefetch decodes the current slide
  s_prefetch_idx = s_current_idx;
  ESP_LOGI(TAG, "Video: stopped, back to slideshow");
}

static void cycle_font(void) {
  s_font_idx = (s_font_idx + 1) % NUM_FONTS;
  ESP_LOGI(TAG, "Font: %s %s", s_font_names[s_font_idx],
           s_size_names[s_size_idx]);
}

static void cycle_size(void) {
  s_size_idx = (s_size_idx + 1) % NUM_SIZES;
  ESP_LOGI(TAG, "Size: %s %s", s_font_names[s_font_idx],
           s_size_names[s_size_idx]);
}

// ══════════════════════════════════════════════════════════════════════════════
// Utilities
// ══════════════════════════════════════════════════════════════════════════════

static int scan_photos(const char *dir) {
  DIR *d = opendir(dir);
  if (!d) {
    ESP_LOGE(TAG, "Cannot open: %s", dir);
    return 0;
  }
  struct dirent *e;
  int n = 0;
  while ((e = readdir(d)) && n < MAX_PHOTOS) {
    if (e->d_type == DT_DIR)
      continue;
    size_t len = strlen(e->d_name);
    bool jpg = (len >= 4 && strcasecmp(e->d_name + len - 4, ".jpg") == 0) ||
               (len >= 5 && strcasecmp(e->d_name + len - 5, ".jpeg") == 0);
    if (!jpg)
      continue;
    size_t pl = strlen(dir) + 1 + len + 1;
    char *p = malloc(pl);
    if (!p)
      continue;
    snprintf(p, pl, "%s/%s", dir, e->d_name);
    s_photos[n++] = p;
  }
  closedir(d);
  return n;
}

// Decode one Baseline JPEG file into out_buf (RGB565, 64-byte aligned).
static size_t decode_jpeg(const char *path, uint8_t *in_buf, uint8_t *out_buf,
                          size_t out_buf_size) {
  int fd = open(path, O_RDONLY);
  if (fd < 0) {
    ESP_LOGE(TAG, "open: %s", path);
    return 0;
  }
  ssize_t n = read(fd, in_buf, JPEG_BUF_SIZE);
  close(fd);
  if (n <= 4 || in_buf[0] != 0xFF || in_buf[1] != 0xD8) {
    ESP_LOGE(TAG, "not JPEG: %s", path);
    return 0;
  }
  jpeg_decode_cfg_t cfg = {
      .output_format = JPEG_DECODE_OUT_FORMAT_RGB565,
      .rgb_order = JPEG_DEC_RGB_ELEMENT_ORDER_BGR,
  };
  uint32_t out_n = 0;
  if (jpeg_decoder_process(s_jpeg, &cfg, in_buf, (size_t)n, out_buf,
                           out_buf_size, &out_n) != ESP_OK) {
    ESP_LOGE(TAG, "decode: %s", path);
    return 0;
  }
  return out_n;
}

// ══════════════════════════════════════════════════════════════════════════════
// Prefetch task — Core 0, prio 6
//
// Waits for PREFETCH_TRIGGER_BIT, decodes the next frame into s_prefetch_buf,
// signals PREFETCH_READY_BIT.  Handles both slideshow and video transparently.
//
// IMPORTANT: captures s_prefetch_buf into a local variable BEFORE decoding.
// This is safe because gui_task only swaps the global pointer AFTER it has
// received PREFETCH_READY_BIT — i.e. after this task has already finished
// writing to it.
// ══════════════════════════════════════════════════════════════════════════════
static void prefetch_task(void *arg) {
  const size_t FRAME_SZ = DISPLAY_W * DISPLAY_H * 2;

  while (1) {
    xEventGroupWaitBits(s_evg, PREFETCH_TRIGGER_BIT, pdTRUE /*clear*/, pdTRUE,
                        portMAX_DELAY);

    // Snapshot the destination pointer before any swap can happen
    uint8_t *dst = s_prefetch_buf;

    if (s_mode == MODE_VIDEO) {
      // ── Video: read next compressed frame + HW decode ────────────
      size_t jpg_sz = avi_read_frame(&s_avi, s_jpeg_in_buf, JPEG_BUF_SIZE);
      if (jpg_sz == 0) {
        avi_rewind(&s_avi);
        jpg_sz = avi_read_frame(&s_avi, s_jpeg_in_buf, JPEG_BUF_SIZE);
      }
      if (jpg_sz > 0) {
        jpeg_decode_cfg_t cfg = {
            .output_format = JPEG_DECODE_OUT_FORMAT_RGB565,
            .rgb_order = JPEG_DEC_RGB_ELEMENT_ORDER_BGR,
        };
        uint32_t out_n = 0;
        if (jpeg_decoder_process(s_jpeg, &cfg, s_jpeg_in_buf, jpg_sz, dst,
                                 FRAME_SZ, &out_n) != ESP_OK) {
          ESP_LOGE(TAG, "Video: HW decode failed");
        }
      }
    } else {
      // ── Slideshow: read next photo + HW decode ───────────────────
      int idx = s_prefetch_idx;
      if (idx < 0)
        idx = s_photo_count - 1;
      if (idx >= s_photo_count)
        idx = 0;
      decode_jpeg(s_photos[idx], s_jpeg_in_buf, dst, FRAME_SZ);
    }

    xEventGroupSetBits(s_evg, PREFETCH_READY_BIT);
  }
}

// ══════════════════════════════════════════════════════════════════════════════
// Compositing helpers
// ══════════════════════════════════════════════════════════════════════════════

static void composite_btn(uint8_t *fb, const gui_btn_t *b) {
  if (!b->img_released || !b->img_pressed)
    return;
  const uint8_t *src = b->pressed ? b->img_pressed : b->img_released;
  for (int row = 0; row < b->h; row++) {
    memcpy(fb + ((b->y + row) * DISPLAY_W + b->x) * 2, src + row * b->w * 2,
           b->w * 2);
  }
}

// ══════════════════════════════════════════════════════════════════════════════
// GUI task — Core 1, prio 5  (the IMGUI render loop)
//
// Fixed-period loop with four clean IMGUI steps:
//   1. poll_input   — read touch, fire button callbacks on rising edge
//   2. update       — swap in prefetched frame, trigger next prefetch
//   3. render       — composite all widgets over the frame
//   4. present      — single blocking draw_bitmap (no concurrent DMA)
// ══════════════════════════════════════════════════════════════════════════════
static void gui_task(void *arg) {
  TickType_t last_wake = xTaskGetTickCount();

  // FPS measurement
  int64_t fps_t0 = esp_timer_get_time();
  int fps_n = 0;
  float fps_val = 0.0f;

  // Kick off the first prefetch right away
  xEventGroupSetBits(s_evg, PREFETCH_TRIGGER_BIT);

  while (1) {

    // ── 1. POLL INPUT ─────────────────────────────────────────────────────
    esp_lcd_touch_read_data(s_touch);
    uint16_t tx[1], ty[1];
    uint8_t tc = 0;
    bool touched = esp_lcd_touch_get_coordinates(s_touch, tx, ty, NULL, &tc, 1);
    for (int i = 0; i < NUM_BTNS; i++) {
      gui_btn_t *b = &s_btns[i];
      bool now = false;
      if (touched && tc > 0) {
        // Coordinates are mirrored (display is rotated 180°)
        int px = (DISPLAY_W - 1) - (int)tx[0];
        int py = (DISPLAY_H - 1) - (int)ty[0];
        now =
            (px >= b->x && px < b->x + b->w && py >= b->y && py < b->y + b->h);
      }
      if (now && !b->pressed && b->on_press)
        b->on_press(); // rising-edge callback
      b->pressed = now;
    }

    // ── 2. UPDATE — wait for prefetch, swap buffers, re-trigger ──────────
    xEventGroupWaitBits(s_evg, PREFETCH_READY_BIT, pdTRUE /*clear*/, pdTRUE,
                        pdMS_TO_TICKS(500));

    // Swap: prefetch_buf (freshly decoded) becomes the new frame_buf
    uint8_t *tmp = s_frame_buf;
    s_frame_buf = s_prefetch_buf;
    s_prefetch_buf = tmp;

    // Advance slideshow index only in slideshow mode
    if (s_mode == MODE_SLIDESHOW) {
      s_current_idx = s_prefetch_idx;
      s_prefetch_idx = (s_current_idx + 1) % s_photo_count;
    }

    // Trigger next prefetch immediately (Core 0 runs in parallel
    // while Core 1 composites and presents the current frame)
    xEventGroupSetBits(s_evg, PREFETCH_TRIGGER_BIT);

    // ── 3. RENDER — composite widgets over s_frame_buf ───────────────────
    const gui_font_t *fnt = current_font();

    // Buttons: blit image + centered label
    for (int i = 0; i < NUM_BTNS; i++) {
      composite_btn(s_frame_buf, &s_btns[i]);
      const char *lbl = s_btns[i].label;
      if (lbl) {
        int tw = gui_text_width(lbl, fnt);
        int bx = s_btns[i].x + (s_btns[i].w - tw) / 2;
        int by = s_btns[i].y + (s_btns[i].h - fnt->line_height) / 2;
        gui_draw_text(s_frame_buf, DISPLAY_W, bx, by, lbl, fnt,
                      0xFFFF); // white
      }
    }

    // Status line (green): mode + live FPS
    {
      char info[64];
      if (s_mode == MODE_VIDEO)
        snprintf(info, sizeof(info), "Video  %.1f FPS", fps_val);
      else
        snprintf(info, sizeof(info), "%s %s  %.1f FPS",
                 s_font_names[s_font_idx], s_size_names[s_size_idx], fps_val);
      gui_draw_text(s_frame_buf, DISPLAY_W, 20, 710, info, fnt, 0x07E0);
    }

    // ── 4. PRESENT ───────────────────────────────────────────────────────
    esp_lcd_panel_draw_bitmap(s_panel, 0, 0, DISPLAY_W, DISPLAY_H, s_frame_buf);

    // ── 5. METRICS ───────────────────────────────────────────────────────
    fps_n++;
    int64_t now = esp_timer_get_time();
    int64_t dt = now - fps_t0;
    if (dt >= 1000000) {
      fps_val = fps_n * 1000000.0f / dt;
      ESP_LOGI(TAG, "FPS: %.1f  mode=%s  photo=%d/%d", fps_val,
               s_mode == MODE_VIDEO ? "VIDEO" : "SLIDE", s_current_idx + 1,
               s_photo_count);
      fps_n = 0;
      fps_t0 = now;
    }

    // ── 6. SLEEP — absorb variable decode/compose time ───────────────────
    vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(FRAME_MS));
  }
}

// ══════════════════════════════════════════════════════════════════════════════
// app_main — init hardware, load assets, start tasks
// ══════════════════════════════════════════════════════════════════════════════
void app_main(void) {
  ESP_LOGI(TAG, "=== IMGUI Slideshow+Video boot ===");

  // 1. Display
  bsp_lcd_handles_t lcd_handles;
  ESP_ERROR_CHECK(bsp_display_new_with_handles(NULL, &lcd_handles));
  s_panel = lcd_handles.panel;
  ESP_ERROR_CHECK(bsp_display_backlight_on());
  ESP_LOGI(TAG, "Display %dx%d", DISPLAY_W, DISPLAY_H);

  // 2. Touch
  ESP_ERROR_CHECK(bsp_touch_new(NULL, &s_touch));

  // 3. SD card
  sdcard_mount();

  // 4. HW JPEG decoder
  jpeg_decode_engine_cfg_t jpeg_cfg = {.intr_priority = 0, .timeout_ms = 500};
  ESP_ERROR_CHECK(jpeg_new_decoder_engine(&jpeg_cfg, &s_jpeg));

  // 5. Allocate frame buffers (64-byte aligned, SPIRAM)
  const size_t FRAME_SZ = DISPLAY_W * DISPLAY_H * 2;
  s_frame_buf = heap_caps_aligned_alloc(64, FRAME_SZ, MALLOC_CAP_SPIRAM);
  s_prefetch_buf = heap_caps_aligned_alloc(64, FRAME_SZ, MALLOC_CAP_SPIRAM);
  s_jpeg_in_buf = heap_caps_aligned_alloc(64, JPEG_BUF_SIZE, MALLOC_CAP_SPIRAM);
  if (!s_frame_buf || !s_prefetch_buf || !s_jpeg_in_buf) {
    ESP_LOGE(TAG, "FATAL: buffer alloc failed");
    return;
  }

  // 6. Button images (shared; all buttons use the same two images)
  const size_t BTN_SZ = ((BTN_W * BTN_H * 2 + 63) & ~63u);
  s_btn_released = heap_caps_aligned_alloc(64, BTN_SZ, MALLOC_CAP_SPIRAM);
  s_btn_pressed_img = heap_caps_aligned_alloc(64, BTN_SZ, MALLOC_CAP_SPIRAM);
  if (s_btn_released && s_btn_pressed_img) {
    size_t r =
        decode_jpeg(BTN_RELEASED_PATH, s_jpeg_in_buf, s_btn_released, BTN_SZ);
    size_t p =
        decode_jpeg(BTN_PRESSED_PATH, s_jpeg_in_buf, s_btn_pressed_img, BTN_SZ);
    if (r && p) {
      ESP_LOGI(TAG, "Button images loaded (%dx%d)", BTN_W, BTN_H);
    } else {
      ESP_LOGW(TAG, "Button images missing or not Baseline JPEG");
      free(s_btn_released);
      s_btn_released = NULL;
      free(s_btn_pressed_img);
      s_btn_pressed_img = NULL;
    }
  }

  // 7. Font table [font_idx][size_idx]
  s_font_table[0][0] = &font_roboto24;
  s_font_table[0][1] = &font_roboto32;
  s_font_table[1][0] = &font_mono24;
  s_font_table[1][1] = &font_mono32;
  s_font_table[2][0] = &font_playfair24;
  s_font_table[2][1] = &font_playfair32;

  // 8. Button descriptors
  s_btns[0] = (gui_btn_t){BTN1_X, BTN1_Y,         BTN_W,
                          BTN_H,  s_btn_released, s_btn_pressed_img,
                          false,  "Play",         start_video};
  s_btns[1] = (gui_btn_t){BTN2_X, BTN2_Y,         BTN_W,
                          BTN_H,  s_btn_released, s_btn_pressed_img,
                          false,  "Stop",         stop_video};
  s_btns[2] = (gui_btn_t){BTN3_X, BTN3_Y,         BTN_W,
                          BTN_H,  s_btn_released, s_btn_pressed_img,
                          false,  "Font",         cycle_font};
  s_btns[3] = (gui_btn_t){BTN4_X, BTN4_Y,         BTN_W,
                          BTN_H,  s_btn_released, s_btn_pressed_img,
                          false,  "Size",         cycle_size};

  // 9. Scan photos; decode first photo into frame_buf (shown on first frame)
  s_photo_count = scan_photos(PHOTOS_DIR);
  ESP_LOGI(TAG, "Photos: %d", s_photo_count);
  if (s_photo_count == 0) {
    ESP_LOGE(TAG, "No photos — halting");
    return;
  }

  decode_jpeg(s_photos[0], s_jpeg_in_buf, s_frame_buf, FRAME_SZ);
  s_current_idx = 0;
  s_prefetch_idx = 1 % s_photo_count;

  // 10. Start tasks
  s_evg = xEventGroupCreate();
  xTaskCreatePinnedToCore(prefetch_task, "prefetch", 6144, NULL, 6, NULL, 0);
  xTaskCreatePinnedToCore(gui_task, "gui", 6144, NULL, 5, NULL, 1);

  ESP_LOGI(TAG, "Tasks started — %d fps target", 1000 / FRAME_MS);
}