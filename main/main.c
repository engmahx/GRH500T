/**
 * ESP32-P4 JPEG Slideshow — Immediate Mode GUI
 *
 * ARCHITECTURE
 * ┌─────────────────────────────────────────────────────┐
 * │  Core 0: prefetch_task (prio 6)                     │
 * │    • Decodes next JPEG photo into s_prefetch_buf    │
 * │    • Sleeps on PREFETCH_TRIGGER_BIT event           │
 * ├─────────────────────────────────────────────────────┤
 * │  Core 1: gui_task (prio 5) — fixed 15fps loop       │
 * │    1. poll_input()   — read touch → s_btn_pressed   │
 * │    2. update()       — swap prefetch → frame buf    │
 * │    3. composite()    — blit widgets into frame buf  │
 * │    4. present()      — single draw_bitmap, no race  │
 * └─────────────────────────────────────────────────────┘
 *
 * Adding a new widget = add a composite_xxx() call in step 3.
 * No mutexes, no concurrent DMA, no separate IO tasks.
 */

#include <string.h>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"

#include "driver/jpeg_decode.h"
#include "esp_lcd_panel_ops.h"
#include "bsp/display.h"
#include "bsp/touch.h"
#include "bsp/esp-bsp.h"
#include "sdcard.h"
#include "avi_player.h"
#include "gui_font.h"
#include "font_roboto24.h"
#include "font_roboto32.h"
#include "font_mono24.h"
#include "font_mono32.h"
#include "font_playfair24.h"
#include "font_playfair32.h"

static const char *TAG = "GUI";

// ── Frame / display ───────────────────────────────────────────────────────────
#define DISPLAY_W       BSP_LCD_H_RES
#define DISPLAY_H       BSP_LCD_V_RES
#define FRAME_MS        67              // render loop period: ~15 fps

// ── Slideshow ─────────────────────────────────────────────────────────────────
#define PHOTOS_DIR      "/sdcard/photos"
#define MAX_PHOTOS      256
#define JPEG_BUF_SIZE   (512 * 1024)   // max compressed JPEG size

// ── Video ─────────────────────────────────────────────────────────────────────
#define VIDEO_PATH      "/sdcard/vid/bk.avi"

// ── Button widget ─────────────────────────────────────────────────────────────
#define BTN_RELEASED_PATH   "/sdcard/btns/released.jpg"
#define BTN_PRESSED_PATH    "/sdcard/btns/pressed.jpg"
#define BTN_W           256
#define BTN_H           256
// Button positions — 4 buttons in a row near the bottom
#define BTN1_X          20
#define BTN1_Y          1000
#define BTN2_X          290
#define BTN2_Y          1000
#define BTN3_X          20
#define BTN3_Y          740
#define BTN4_X          290
#define BTN4_Y          740

// ── Prefetch pipeline event bits ──────────────────────────────────────────────
#define PREFETCH_READY_BIT   BIT0
#define PREFETCH_TRIGGER_BIT BIT1

// ── Global handles ────────────────────────────────────────────────────────────
static esp_lcd_panel_handle_t  s_panel = NULL;
static esp_lcd_touch_handle_t  s_touch = NULL;
static jpeg_decoder_handle_t   s_jpeg  = NULL;
static EventGroupHandle_t      s_evg   = NULL;

// ── Frame buffers (double-buffered) ───────────────────────────────────────────
// s_frame_buf    = current frame being rendered / on screen
// s_prefetch_buf = prefetch_task decodes the NEXT photo here
static uint8_t *s_frame_buf    = NULL;
static uint8_t *s_prefetch_buf = NULL;
static uint8_t *s_jpeg_in_buf  = NULL;  // JPEG compressed data (prefetch task)

// ── Slideshow state ───────────────────────────────────────────────────────────
static char *s_photos[MAX_PHOTOS];
static int   s_photo_count  = 0;
static int   s_current_idx  = 0;
static int   s_prefetch_idx = 0;

// ── Input state ───────────────────────────────────────────────────────────────
typedef void (*btn_callback_t)(void);  // on-press callback

typedef struct {
    int      x, y;              // top-left position on screen
    int      w, h;              // size in pixels
    uint8_t *img_released;      // decoded RGB565 image — normal state
    uint8_t *img_pressed;       // decoded RGB565 image — pressed state
    bool     pressed;           // true while finger is inside this button
    bool     was_pressed;       // previous frame state (for edge detection)
    const char *label;          // text to draw centered on the button
    btn_callback_t on_press;    // called once on press (NULL = no action)
} gui_btn_t;

#define NUM_BTNS 4
static gui_btn_t s_btns[NUM_BTNS];

// ── Font cycling state ────────────────────────────────────────────────────────
#define NUM_FONTS 3
#define NUM_SIZES 2

static const char *s_font_names[NUM_FONTS] = { "Roboto", "Mono", "Playfair" };
static const char *s_size_names[NUM_SIZES] = { "24px", "32px" };

// 2D font table: s_font_table[font_idx][size_idx]
static const gui_font_t *s_font_table[NUM_FONTS][NUM_SIZES];
static int s_font_idx = 0;   // current font index (0..2)
static int s_size_idx = 0;   // current size index (0..1)

static const gui_font_t *current_font(void) {
    return s_font_table[s_font_idx][s_size_idx];
}

// Callbacks
static void cycle_font(void) {
    s_font_idx = (s_font_idx + 1) % NUM_FONTS;
    ESP_LOGI(TAG, "Font: %s %s", s_font_names[s_font_idx], s_size_names[s_size_idx]);
}
static void cycle_size(void) {
    s_size_idx = (s_size_idx + 1) % NUM_SIZES;
    ESP_LOGI(TAG, "Size: %s %s", s_font_names[s_font_idx], s_size_names[s_size_idx]);
}

// ── Mode state: slideshow vs video ─────────────────────────────────────────
typedef enum { MODE_SLIDESHOW, MODE_VIDEO } gui_mode_t;
static gui_mode_t   s_mode = MODE_SLIDESHOW;
static avi_handle_t s_avi  = {0};

static void start_video(void) {
    if (s_mode == MODE_VIDEO) return;   // already playing
    // Drain any in-flight prefetch so s_jpeg_in_buf and HW decoder are free
    xEventGroupWaitBits(s_evg, PREFETCH_READY_BIT,
                        pdTRUE, pdTRUE, pdMS_TO_TICKS(200));
    if (avi_open(&s_avi, VIDEO_PATH)) {
        s_mode = MODE_VIDEO;
        ESP_LOGI(TAG, "Video: playing %s", VIDEO_PATH);
    } else {
        ESP_LOGW(TAG, "Video: failed to open %s", VIDEO_PATH);
    }
}
static void stop_video(void) {
    if (s_mode == MODE_SLIDESHOW) return;
    avi_close(&s_avi);
    s_mode = MODE_SLIDESHOW;
    ESP_LOGI(TAG, "Video: stopped, back to slideshow");
}

// ── Button images (shared by all buttons) ─────────────────────────────────────
static uint8_t *s_btn_released    = NULL;  // decoded RGB565, BTN_W×BTN_H
static uint8_t *s_btn_pressed_img = NULL;

// ══════════════════════════════════════════════════════════════════════════════
// Utilities
// ══════════════════════════════════════════════════════════════════════════════

static int scan_photos(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) { ESP_LOGE(TAG, "Cannot open: %s", dir); return 0; }
    struct dirent *e;
    int n = 0;
    while ((e = readdir(d)) && n < MAX_PHOTOS) {
        if (e->d_type == DT_DIR) continue;
        size_t len = strlen(e->d_name);
        bool jpg = (len >= 4 && strcasecmp(e->d_name + len - 4, ".jpg")  == 0)
                || (len >= 5 && strcasecmp(e->d_name + len - 5, ".jpeg") == 0);
        if (!jpg) continue;
        size_t pl = strlen(dir) + 1 + len + 1;
        char *p = malloc(pl);
        if (!p) continue;
        snprintf(p, pl, "%s/%s", dir, e->d_name);
        s_photos[n++] = p;
    }
    closedir(d);
    return n;
}

// Decode a Baseline JPEG file into out_buf (RGB565).
// out_buf_size must be 64-byte aligned (use JPEG_ALIGN macro below).
#define JPEG_ALIGN(n)  (((n) + 63) & ~63)

static size_t decode_jpeg(const char *path,
                           uint8_t *in_buf,
                           uint8_t *out_buf, size_t out_buf_size)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) { ESP_LOGE(TAG, "open: %s", path); return 0; }
    ssize_t n = read(fd, in_buf, JPEG_BUF_SIZE);
    close(fd);
    if (n <= 4 || in_buf[0] != 0xFF || in_buf[1] != 0xD8) {
        ESP_LOGE(TAG, "not a JPEG: %s", path); return 0;
    }
    jpeg_decode_cfg_t cfg = {
        .output_format = JPEG_DECODE_OUT_FORMAT_RGB565,
        .rgb_order     = JPEG_DEC_RGB_ELEMENT_ORDER_BGR,
    };
    uint32_t out_n = 0;
    if (jpeg_decoder_process(s_jpeg, &cfg, in_buf, (size_t)n,
                             out_buf, out_buf_size, &out_n) != ESP_OK) {
        ESP_LOGE(TAG, "decode: %s", path); return 0;
    }
    return out_n;
}

// Prefetch task — Core 0
// Woken by PREFETCH_TRIGGER_BIT.  Handles both slideshow and video.
// ──────────────────────────────────────────────────────────────────────────────
static void prefetch_task(void *arg)
{
    while (1) {
        xEventGroupWaitBits(s_evg, PREFETCH_TRIGGER_BIT,
                            pdTRUE, pdTRUE, portMAX_DELAY);

        uint8_t *dst = s_prefetch_buf;
        size_t frame_sz = DISPLAY_W * DISPLAY_H * 2;

        if (s_mode == MODE_VIDEO) {
            // ── Video: read next AVI frame + HW decode ──────────────────
            size_t jpg_sz = avi_read_frame(&s_avi, s_jpeg_in_buf, JPEG_BUF_SIZE);
            if (jpg_sz == 0) {
                avi_rewind(&s_avi);
                jpg_sz = avi_read_frame(&s_avi, s_jpeg_in_buf, JPEG_BUF_SIZE);
            }
            if (jpg_sz > 0) {
                jpeg_decode_cfg_t cfg = {
                    .output_format = JPEG_DECODE_OUT_FORMAT_RGB565,
                    .rgb_order     = JPEG_DEC_RGB_ELEMENT_ORDER_BGR,
                };
                uint32_t out_n = 0;
                jpeg_decoder_process(s_jpeg, &cfg,
                                     s_jpeg_in_buf, jpg_sz,
                                     dst, frame_sz, &out_n);
            }
        } else {
            // ── Slideshow: read next photo + HW decode ──────────────────
            int idx = s_prefetch_idx;
            if (idx < 0)              idx = s_photo_count - 1;
            if (idx >= s_photo_count) idx = 0;
            decode_jpeg(s_photos[idx], s_jpeg_in_buf, dst, frame_sz);
        }

        xEventGroupSetBits(s_evg, PREFETCH_READY_BIT);
    }
}

// ══════════════════════════════════════════════════════════════════════════════
// GUI compositing helpers
// ══════════════════════════════════════════════════════════════════════════════

// Composite one button into the frame buffer.
static void composite_btn(uint8_t *fb, const gui_btn_t *b)
{
    if (!b->img_released || !b->img_pressed) return;
    const uint8_t *src = b->pressed ? b->img_pressed : b->img_released;
    for (int row = 0; row < b->h; row++) {
        memcpy(fb + ((b->y + row) * DISPLAY_W + b->x) * 2,
               src + row * b->w * 2,
               b->w * 2);
    }
}

// ══════════════════════════════════════════════════════════════════════════════
// GUI task — Core 1  (the IMGUI render loop)
// ══════════════════════════════════════════════════════════════════════════════
static void gui_task(void *arg)
{
    TickType_t last_wake = xTaskGetTickCount();
    bool first_frame = true;

    // FPS counter state
    int64_t fps_t0 = esp_timer_get_time();
    int     fps_n  = 0;

    while (1) {
        // ── 1. POLL INPUT — hit-test touch against each button ────────────────
        esp_lcd_touch_read_data(s_touch);
        uint16_t tx[1], ty[1];
        uint8_t  tc = 0;
        bool ok = esp_lcd_touch_get_coordinates(s_touch, tx, ty, NULL, &tc, 1);

        for (int i = 0; i < NUM_BTNS; i++) {
            gui_btn_t *b = &s_btns[i];
            bool now_pressed = false;
            if (ok && tc > 0) {
                int x = (DISPLAY_W - 1) - (int)tx[0];
                int y = (DISPLAY_H - 1) - (int)ty[0];
                now_pressed = (x >= b->x && x < b->x + b->w &&
                               y >= b->y && y < b->y + b->h);
            }
            // Fire callback on rising edge (finger just touched)
            if (now_pressed && !b->pressed && b->on_press) {
                b->on_press();
            }
            b->pressed = now_pressed;
        }

        // ── 2. UPDATE ── swap in the prefetched frame ─────────────────────────
        if (first_frame) {
            // First frame already in s_frame_buf from app_main.
            first_frame = false;
            // Kick off first prefetch (video or slideshow)
            if (s_mode != MODE_VIDEO) {
                s_prefetch_idx = (s_current_idx + 1) % s_photo_count;
            }
            xEventGroupSetBits(s_evg, PREFETCH_TRIGGER_BIT);
        } else {
            // Wait for prefetch to finish (runs on Core 0)
            xEventGroupWaitBits(s_evg, PREFETCH_READY_BIT,
                                pdTRUE, pdTRUE, pdMS_TO_TICKS(500));

            // Swap: prefetched frame becomes the display buffer
            uint8_t *tmp   = s_frame_buf;
            s_frame_buf    = s_prefetch_buf;
            s_prefetch_buf = tmp;

            if (s_mode != MODE_VIDEO) {
                s_current_idx  = s_prefetch_idx;
                s_prefetch_idx = (s_current_idx + 1) % s_photo_count;
            }

            // Trigger next prefetch immediately
            xEventGroupSetBits(s_evg, PREFETCH_TRIGGER_BIT);
        }

        // ── 3. RENDER — composite all widgets into s_frame_buf ───────────────
        for (int i = 0; i < NUM_BTNS; i++)
            composite_btn(s_frame_buf, &s_btns[i]);

        // Draw button labels (centered, current font, white text)
        const gui_font_t *fnt = current_font();
        for (int i = 0; i < NUM_BTNS; i++) {
            gui_btn_t *b = &s_btns[i];
            if (!b->label) continue;
            int tw = gui_text_width(b->label, fnt);
            int tx2 = b->x + (b->w - tw) / 2;
            int ty2 = b->y + (b->h - fnt->line_height) / 2;
            gui_draw_text(s_frame_buf, DISPLAY_W, tx2, ty2,
                          b->label, fnt, 0xFFFF);  // white
        }

        // Show status line above the buttons
        {
            char info[64];
            // Compute current FPS from the existing counter
            int64_t now_us = esp_timer_get_time();
            int64_t dt     = now_us - fps_t0;
            float   fps_val = (dt > 0) ? (fps_n * 1000000.0f / dt) : 0.0f;

            if (s_mode == MODE_VIDEO) {
                snprintf(info, sizeof(info), "Video  %.1f FPS", fps_val);
            } else {
                snprintf(info, sizeof(info), "%s %s  %.1f FPS",
                         s_font_names[s_font_idx], s_size_names[s_size_idx],
                         fps_val);
            }
            gui_draw_text(s_frame_buf, DISPLAY_W, 20, 710,
                          info, fnt, 0x07E0);  // green
        }

        // ── 4. PRESENT — single draw_bitmap, no concurrent DMA ───────────────
        esp_lcd_panel_draw_bitmap(s_panel, 0, 0, DISPLAY_W, DISPLAY_H,
                                  s_frame_buf);

        // ── 5. FPS counter ────────────────────────────────────────────────────
        fps_n++;
        int64_t now = esp_timer_get_time();
        if (now - fps_t0 >= 1000000) {
            int fps = (int)(fps_n * 1000000LL / (now - fps_t0));
            int ms  = (int)((now - fps_t0) / 1000 / fps_n);
            ESP_LOGI(TAG, "FPS: %d  (%d ms/frame)  photo %d/%d",
                     fps, ms, s_current_idx + 1, s_photo_count);
            fps_n = 0; fps_t0 = now;
        }

        // ── 6. SLEEP — fixed-period loop ────────────────────────────────────
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(FRAME_MS));
    }
}

// ══════════════════════════════════════════════════════════════════════════════
// app_main — init hardware, load assets, start tasks
// ══════════════════════════════════════════════════════════════════════════════
void app_main(void)
{
    ESP_LOGI(TAG, "=== IMGUI Slideshow boot ===");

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
    jpeg_decode_engine_cfg_t jpeg_cfg = { .intr_priority = 0, .timeout_ms = 500 };
    ESP_ERROR_CHECK(jpeg_new_decoder_engine(&jpeg_cfg, &s_jpeg));

    // 5. Allocate frame buffers (64-byte aligned, in SPIRAM)
    size_t frame_sz = DISPLAY_W * DISPLAY_H * 2;   // already 64-byte aligned for 800×1280
    s_frame_buf    = heap_caps_aligned_alloc(64, frame_sz,      MALLOC_CAP_SPIRAM);
    s_prefetch_buf = heap_caps_aligned_alloc(64, frame_sz,      MALLOC_CAP_SPIRAM);
    s_jpeg_in_buf  = heap_caps_aligned_alloc(64, JPEG_BUF_SIZE, MALLOC_CAP_SPIRAM);
    if (!s_frame_buf || !s_prefetch_buf || !s_jpeg_in_buf) {
        ESP_LOGE(TAG, "FATAL: buffer alloc failed"); return;
    }

    // 6. Button images — shared by all buttons (same images, different positions)
    size_t btn_sz = JPEG_ALIGN(BTN_W * BTN_H * 2);
    s_btn_released    = heap_caps_aligned_alloc(64, btn_sz, MALLOC_CAP_SPIRAM);
    s_btn_pressed_img = heap_caps_aligned_alloc(64, btn_sz, MALLOC_CAP_SPIRAM);
    if (s_btn_released && s_btn_pressed_img) {
        size_t r = decode_jpeg(BTN_RELEASED_PATH, s_jpeg_in_buf, s_btn_released,    btn_sz);
        size_t p = decode_jpeg(BTN_PRESSED_PATH,  s_jpeg_in_buf, s_btn_pressed_img, btn_sz);
        if (r && p) {
            ESP_LOGI(TAG, "Button images loaded (%dx%d)", BTN_W, BTN_H);
        } else {
            ESP_LOGW(TAG, "Button images missing or not Baseline JPEG");
            free(s_btn_released);    s_btn_released    = NULL;
            free(s_btn_pressed_img); s_btn_pressed_img = NULL;
        }
    }

    // Initialise font table: [font_idx][size_idx]
    s_font_table[0][0] = &font_roboto24;
    s_font_table[0][1] = &font_roboto32;
    s_font_table[1][0] = &font_mono24;
    s_font_table[1][1] = &font_mono32;
    s_font_table[2][0] = &font_playfair24;
    s_font_table[2][1] = &font_playfair32;

    // Initialise button descriptors — 4 buttons
    s_btns[0] = (gui_btn_t){ BTN1_X, BTN1_Y, BTN_W, BTN_H,
                              s_btn_released, s_btn_pressed_img,
                              false, false, "Play", start_video };
    s_btns[1] = (gui_btn_t){ BTN2_X, BTN2_Y, BTN_W, BTN_H,
                              s_btn_released, s_btn_pressed_img,
                              false, false, "Stop", stop_video };
    s_btns[2] = (gui_btn_t){ BTN3_X, BTN3_Y, BTN_W, BTN_H,
                              s_btn_released, s_btn_pressed_img,
                              false, false, "Font", cycle_font };
    s_btns[3] = (gui_btn_t){ BTN4_X, BTN4_Y, BTN_W, BTN_H,
                              s_btn_released, s_btn_pressed_img,
                              false, false, "Size", cycle_size };
    ESP_LOGI(TAG, "Buttons: %d, Fonts: %d x %d sizes", NUM_BTNS, NUM_FONTS, NUM_SIZES);

    // 7. Scan slideshow photos
    s_photo_count = scan_photos(PHOTOS_DIR);
    ESP_LOGI(TAG, "Photos: %d", s_photo_count);
    if (s_photo_count == 0) { ESP_LOGE(TAG, "No photos — halting"); return; }

    // 8. Decode first photo into frame_buf (shown on frame 1)
    decode_jpeg(s_photos[0], s_jpeg_in_buf, s_frame_buf, frame_sz);
    s_current_idx  = 0;
    s_prefetch_idx = 0;

    // 9. Start tasks
    s_evg = xEventGroupCreate();
    xTaskCreatePinnedToCore(prefetch_task, "prefetch", 4096, NULL, 6, NULL, 0);
    xTaskCreatePinnedToCore(gui_task,      "gui",      4096, NULL, 5, NULL, 1);

    ESP_LOGI(TAG, "Tasks started. Frame: %d ms (%d fps)", FRAME_MS, 1000 / FRAME_MS);
}