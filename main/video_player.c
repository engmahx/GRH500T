#include <stdio.h>
#include <string.h>
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_check.h"
#include "driver/jpeg_decode.h"
#include "lvgl.h"
#include "ui.h"
#include "video_player.h"
#include "bsp/esp-bsp.h"

static const char *TAG = "VIDEO_PLAYER";


#define VIDEO_PLAYER_STACK_SIZE 8192
#define VIDEO_PLAYER_PRIORITY   4
#define JPEG_DEC_IO_BUFFER_SIZE 4096
#define FRAME_INDEX_MAGIC 0x46524D49  // "FRMI" - Frame Index magic number
#define FRAME_INDEX_VERSION 1

// Frame index structures
typedef struct {
    uint32_t offset;  // Byte offset in file where frame starts
    uint32_t size;    // Size of frame in bytes
} frame_index_entry_t;

typedef struct {
    uint32_t magic;       // Magic number for validation
    uint32_t version;     // Index file version
    uint32_t frame_count; // Number of frames
    frame_index_entry_t *entries; // Array of frame entries
} video_index_t;

typedef struct {
    char filename[128];
    lv_obj_t *img_obj;
    bool playing;
    bool stop_req;
    TaskHandle_t task_handle;
    jpeg_decoder_handle_t jpeg_handle;
    video_index_t *index;  // Frame index for fast seeking
} video_player_ctx_t;

static video_player_ctx_t s_ctx = {0};

static esp_err_t jpeg_decoder_init(void)
{
    if (s_ctx.jpeg_handle) {
        return ESP_OK;
    }

    jpeg_decode_engine_cfg_t decode_eng_cfg = {
        .intr_priority = 0,
        .timeout_ms = 100,
    };

    return jpeg_new_decoder_engine(&decode_eng_cfg, &s_ctx.jpeg_handle);
}

// Build frame index by scanning the entire video file
static video_index_t* build_frame_index(const char *video_path)
{
    ESP_LOGI(TAG, "Building frame index for: %s", video_path);
    int64_t t_start = esp_timer_get_time();
    
    FILE *fp = fopen(video_path, "rb");
    if (!fp) {
        ESP_LOGE(TAG, "Failed to open video file for indexing");
        return NULL;
    }
    
    // Allocate index structure
    video_index_t *index = heap_caps_calloc(1, sizeof(video_index_t), MALLOC_CAP_SPIRAM);
    if (!index) {
        fclose(fp);
        return NULL;
    }
    
    index->magic = FRAME_INDEX_MAGIC;
    index->version = FRAME_INDEX_VERSION;
    index->frame_count = 0;
    
    // Pre-allocate space for up to 1000 frames (expandable)
    uint32_t capacity = 1000;
    index->entries = heap_caps_calloc(capacity, sizeof(frame_index_entry_t), MALLOC_CAP_SPIRAM);
    if (!index->entries) {
        free(index);
        fclose(fp);
        return NULL;
    }
    
    // Scan file for JPEG frames
    uint32_t frame_start = 0;
    bool in_frame = false;
    bool last_was_ff = false;
    uint32_t pos = 0;
    
    uint8_t buf[4096];
    size_t n;
    
    while ((n = fread(buf, 1, sizeof(buf), fp)) > 0) {
        for (size_t i = 0; i < n; i++, pos++) {
            uint8_t byte = buf[i];
            
            if (last_was_ff) {
                if (byte == 0xD8 && !in_frame) {
                    // Start of Image (SOI)
                    frame_start = pos - 1;  // Include the 0xFF
                    in_frame = true;
                } else if (byte == 0xD9 && in_frame) {
                    // End of Image (EOI)
                    uint32_t frame_size = (pos + 1) - frame_start;
                    
                    // Expand array if needed
                    if (index->frame_count >= capacity) {
                        capacity *= 2;
                        frame_index_entry_t *new_entries = heap_caps_realloc(
                            index->entries, 
                            capacity * sizeof(frame_index_entry_t), 
                            MALLOC_CAP_SPIRAM
                        );
                        if (!new_entries) {
                            ESP_LOGE(TAG, "Failed to expand index array");
                            break;
                        }
                        index->entries = new_entries;
                    }
                    
                    // Add frame to index
                    index->entries[index->frame_count].offset = frame_start;
                    index->entries[index->frame_count].size = frame_size;
                    index->frame_count++;
                    in_frame = false;
                }
                last_was_ff = (byte == 0xFF);
            } else {
                last_was_ff = (byte == 0xFF);
            }
        }
    }
    
    fclose(fp);
    
    int64_t t_end = esp_timer_get_time();
    ESP_LOGI(TAG, "Index built: %lu frames in %lld ms", 
             index->frame_count, (t_end - t_start) / 1000);
    
    return index;
}

// Save frame index to file
static bool save_frame_index(const char *video_path, video_index_t *index)
{
    char index_path[256];
    snprintf(index_path, sizeof(index_path), "%s.idx", video_path);
    
    FILE *fp = fopen(index_path, "wb");
    if (!fp) {
        ESP_LOGW(TAG, "Failed to create index file: %s", index_path);
        return false;
    }
    
    // Write header
    fwrite(&index->magic, sizeof(uint32_t), 1, fp);
    fwrite(&index->version, sizeof(uint32_t), 1, fp);
    fwrite(&index->frame_count, sizeof(uint32_t), 1, fp);
    
    // Write frame entries
    fwrite(index->entries, sizeof(frame_index_entry_t), index->frame_count, fp);
    
    fclose(fp);
    ESP_LOGI(TAG, "Index saved to: %s", index_path);
    return true;
}

// Load frame index from file
static video_index_t* load_frame_index(const char *video_path)
{
    char index_path[256];
    snprintf(index_path, sizeof(index_path), "%s.idx", video_path);
    
    FILE *fp = fopen(index_path, "rb");
    if (!fp) {
        ESP_LOGI(TAG, "No index file found, will build new index");
        return NULL;
    }
    
    video_index_t *index = heap_caps_calloc(1, sizeof(video_index_t), MALLOC_CAP_SPIRAM);
    if (!index) {
        fclose(fp);
        return NULL;
    }
    
    // Read header
    if (fread(&index->magic, sizeof(uint32_t), 1, fp) != 1 ||
        fread(&index->version, sizeof(uint32_t), 1, fp) != 1 ||
        fread(&index->frame_count, sizeof(uint32_t), 1, fp) != 1) {
        ESP_LOGE(TAG, "Failed to read index header");
        free(index);
        fclose(fp);
        return NULL;
    }
    
    // Validate
    if (index->magic != FRAME_INDEX_MAGIC || index->version != FRAME_INDEX_VERSION) {
        ESP_LOGE(TAG, "Invalid index file (magic: 0x%lx, version: %lu)", 
                 index->magic, index->version);
        free(index);
        fclose(fp);
        return NULL;
    }
    
    // Allocate and read entries
    index->entries = heap_caps_calloc(index->frame_count, sizeof(frame_index_entry_t), MALLOC_CAP_SPIRAM);
    if (!index->entries) {
        free(index);
        fclose(fp);
        return NULL;
    }
    
    if (fread(index->entries, sizeof(frame_index_entry_t), index->frame_count, fp) != index->frame_count) {
        ESP_LOGE(TAG, "Failed to read index entries");
        free(index->entries);
        free(index);
        fclose(fp);
        return NULL;
    }
    
    fclose(fp);
    ESP_LOGI(TAG, "Index loaded: %lu frames from %s", index->frame_count, index_path);
    return index;
}

// Free frame index
static void free_frame_index(video_index_t *index)
{
    if (index) {
        if (index->entries) {
            free(index->entries);
        }
        free(index);
    }
}

// Read frame using index (replaces find_jpeg_frame)
// Returns: 0 on success, -1 on normal error, -2 on I/O error (SD card ejection)
static int read_indexed_frame(FILE *fp, video_index_t *index, uint32_t frame_num, 
                               uint8_t *buffer, size_t buffer_size, size_t *frame_size)
{
    if (!index || frame_num >= index->frame_count) {
        return -1;
    }
    
    frame_index_entry_t *entry = &index->entries[frame_num];
    
    if (entry->size > buffer_size) {
        ESP_LOGE(TAG, "Frame %lu size (%lu) exceeds buffer size (%u)", 
                 frame_num, entry->size, buffer_size);
        return -1;
    }
    
    // Seek to frame position - check for errors
    if (fseek(fp, entry->offset, SEEK_SET) != 0) {
        ESP_LOGE(TAG, "Failed to seek to frame %lu at offset %lu", frame_num, entry->offset);
        // Check if it's due to SD card ejection or file I/O error
        if (ferror(fp)) {
            ESP_LOGE(TAG, "File error detected - possible SD card ejection");
            return -2; // Special error code for I/O errors
        }
        return -1;
    }
    
    // Read frame data - check for errors
    size_t read = fread(buffer, 1, entry->size, fp);
    if (read != entry->size) {
        ESP_LOGE(TAG, "Failed to read frame %lu (got %u of %lu bytes)", 
                 frame_num, read, entry->size);
        // Check if it's due to SD card ejection or file I/O error
        if (ferror(fp)) {
            ESP_LOGE(TAG, "File error detected - possible SD card ejection");
            return -2; // Special error code for I/O errors
        }
        return -1;
    }
    
    *frame_size = entry->size;
    return 0;
}

static int find_jpeg_frame(FILE *fp, uint8_t *buffer, size_t buffer_size, size_t *frame_size, uint8_t *work_buf, size_t work_buf_size)

{
    size_t count = 0;
    bool soi_found = false;
    bool last_byte_was_ff = false;
    
    // Read directly into the target buffer in larger chunks
    // We will manage the buffer filling manually
    
    while (1) {
        size_t n = fread(work_buf, 1, work_buf_size, fp);
        if (n == 0) return -1; // EOF or error

        for (size_t i = 0; i < n; i++) {
            uint8_t byte = work_buf[i];

            if (last_byte_was_ff) {
                if (byte == 0xD8) {
                    // SOI (Start of Image)
                    if (!soi_found) {
                        soi_found = true;
                        if (count + 2 > buffer_size) return -1;
                        buffer[count++] = 0xFF;
                        buffer[count++] = 0xD8;
                    }
                    last_byte_was_ff = false;
                } else if (byte == 0xD9) {
                    // EOI (End of Image)
                    if (soi_found) {
                        if (count + 2 > buffer_size) return -1;
                        buffer[count++] = 0xFF;
                        buffer[count++] = 0xD9;
                        *frame_size = count;

                        // Important: Check if we have leftover bytes in work_buf
                        // We consumed 'i' (inclusive) from 'n'. 
                        // Leftover is n - 1 - i.
                        long seek_back = (long)n - 1 - (long)i;
                        if (seek_back > 0) {
                            fseek(fp, -seek_back, SEEK_CUR);
                        }
                        return 0;
                    }
                    last_byte_was_ff = false;
                } else if (byte == 0xFF) {
                    // FF FF sequence - just append the first FF and stay in FF state for the next
                    if (soi_found) {
                        if (count + 1 > buffer_size) return -1;
                        buffer[count++] = 0xFF;
                    }
                    last_byte_was_ff = true; 
                } else {
                    // FF XX where XX is not D8, D9, or FF. It's a marker or data.
                    if (soi_found) {
                        if (count + 2 > buffer_size) return -1;
                        buffer[count++] = 0xFF;
                        buffer[count++] = byte;
                    }
                    last_byte_was_ff = false;
                }
            } else {
                if (byte == 0xFF) {
                    last_byte_was_ff = true;
                } else {
                    if (soi_found) {
                        if (count + 1 > buffer_size) return -1;
                        buffer[count++] = byte;
                    }
                }
            }
        }
    }
    return -1;
}

static void video_player_task(void *arg)
{
    FILE *fp = fopen(s_ctx.filename, "rb");
    if (!fp) {
        ESP_LOGE(TAG, "Failed to open video file: %s", s_ctx.filename);
        s_ctx.playing = false;
        vTaskDelete(NULL);
        return;
    }
    
    // Increase file buffer to 64KB to reduce SPIFFS overhead
    uint8_t *file_buf = heap_caps_malloc(262144, MALLOC_CAP_SPIRAM);
    if (file_buf) {
        setvbuf(fp, (char *)file_buf, _IOFBF, 262144);
    } else {
        ESP_LOGW(TAG, "Failed to allocate file buffer, using default");
    }

    // Work buffer for find_jpeg_frame to avoid stack usage/repeated malloc
    size_t work_buf_size = 32768; 
    uint8_t *work_buf = heap_caps_malloc(work_buf_size, MALLOC_CAP_SPIRAM);

    // Increase buffer size to handle larger I-frames (was 100KB)
    size_t in_buf_size = 256 * 1024; 
    uint8_t *in_buf = heap_caps_aligned_alloc(64, in_buf_size, MALLOC_CAP_SPIRAM);
    
    uint32_t aligned_w = (800 + 15) & ~15;
    uint32_t aligned_h = (400 + 15) & ~15;
    if(ui_Screen3) {
        aligned_h = (975 + 15) & ~15;
    }
    size_t out_buf_size = aligned_w * aligned_h * 2; 
    
    // Double buffering: allocate two output buffers for ping-pong operation
    uint8_t *out_buf_a = heap_caps_aligned_alloc(64, out_buf_size, MALLOC_CAP_SPIRAM);
    uint8_t *out_buf_b = heap_caps_aligned_alloc(64, out_buf_size, MALLOC_CAP_SPIRAM);

    if (!in_buf || !out_buf_a || !out_buf_b || !work_buf) {
        ESP_LOGE(TAG, "Failed to allocate video buffers (Need %d bytes x2)", (int)out_buf_size);
        ESP_LOGE(TAG, "Allocation status: in_buf=%p, out_buf_a=%p, out_buf_b=%p, work_buf=%p", 
                 in_buf, out_buf_a, out_buf_b, work_buf);
        if (in_buf) free(in_buf);
        if (out_buf_a) free(out_buf_a);
        if (out_buf_b) free(out_buf_b);
        if (file_buf) free(file_buf);
        if (work_buf) free(work_buf);
        fclose(fp);
        s_ctx.playing = false;
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "Video buffers allocated successfully:");
    ESP_LOGI(TAG, "  out_buf_a=%p, out_buf_b=%p (size=%d each)", out_buf_a, out_buf_b, (int)out_buf_size);
    ESP_LOGI(TAG, "Video playback started: %s", s_ctx.filename);
    
    // Load or build frame index
    video_index_t *index = load_frame_index(s_ctx.filename);
    if (!index) {
        index = build_frame_index(s_ctx.filename);
        if (index) {
            save_frame_index(s_ctx.filename, index);
        } else {
            ESP_LOGE(TAG, "Failed to build frame index");
            free(in_buf);
            free(out_buf_a);
            free(out_buf_b);
            if (file_buf) free(file_buf);
            if (work_buf) free(work_buf);
            fclose(fp);
            s_ctx.playing = false;
            vTaskDelete(NULL);
            return;
        }
    }
    s_ctx.index = index;

    jpeg_decode_cfg_t decode_cfg = {
        .output_format = JPEG_DECODE_OUT_FORMAT_RGB565,
        .rgb_order = JPEG_DEC_RGB_ELEMENT_ORDER_BGR, 
    };

    // Double buffering: create two image descriptors
    lv_image_dsc_t img_dsc_a = {0};
    img_dsc_a.header.cf = LV_COLOR_FORMAT_RGB565;
    img_dsc_a.data = out_buf_a;

    lv_image_dsc_t img_dsc_b = {0};
    img_dsc_b.header.cf = LV_COLOR_FORMAT_RGB565;
    img_dsc_b.data = out_buf_b;

    TickType_t xLastWakeTime = xTaskGetTickCount();
    uint32_t current_frame = 0;
    uint8_t buffer_index = 0;  // 0 = buffer A, 1 = buffer B

    while (!s_ctx.stop_req) {
        size_t frame_size = 0;
        int64_t t_start = esp_timer_get_time();
        
        // Use indexed frame reading with error detection
        int result = read_indexed_frame(fp, index, current_frame, in_buf, in_buf_size, &frame_size);
        
        if (result == -2) {
            // File I/O error detected - likely SD card ejection
            ESP_LOGE(TAG, "SD card ejection or I/O error detected, stopping playback gracefully");
            break; // Exit the loop and clean up
        }
        
        if (result != 0) {
            // Loop back to start (normal EOF or error)
            current_frame = 0;
            continue;
        }
        
        int64_t t_find = esp_timer_get_time();
        current_frame++;

        // Validate JPEG frame data before decoding
        if (frame_size < 4 || in_buf[0] != 0xFF || in_buf[1] != 0xD8 || 
            in_buf[frame_size-2] != 0xFF || in_buf[frame_size-1] != 0xD9) {
            ESP_LOGE(TAG, "Frame %lu: Invalid JPEG markers (size=%d, SOI=%02X%02X, EOI=%02X%02X)", 
                     current_frame-1, frame_size, 
                     in_buf[0], in_buf[1], 
                     in_buf[frame_size-2], in_buf[frame_size-1]);
            // Skip this frame and continue
            continue;
        }

        // Select current buffer and descriptor based on ping-pong index
        uint8_t *current_out_buf = (buffer_index == 0) ? out_buf_a : out_buf_b;
        lv_image_dsc_t *current_img_dsc = (buffer_index == 0) ? &img_dsc_a : &img_dsc_b;

        uint32_t out_size = 0;
        esp_err_t ret = jpeg_decoder_process(s_ctx.jpeg_handle, &decode_cfg, in_buf, frame_size, current_out_buf, out_buf_size, &out_size);
        int64_t t_decode = esp_timer_get_time();
        
        // Log performance every 30 frames
        static int frame_count = 0;
        if (++frame_count % 30 == 0) {
            ESP_LOGI(TAG, "Find: %lld us, Decode: %lld us, Size: %d, Buffer: %c", 
                     (t_find - t_start), (t_decode - t_find), frame_size, (buffer_index == 0) ? 'A' : 'B');
        }

        if (ret == ESP_OK) {
            current_img_dsc->header.w = 800;
            if(ui_Screen1 || ui_Screen2) {
                current_img_dsc->header.h = 400;
            } else {
                current_img_dsc->header.h = 975;
            }
            current_img_dsc->data_size = out_size;

            // Display the current buffer while the next frame will decode to the other buffer
            bsp_display_lock(0);
            if (s_ctx.img_obj) {
                lv_image_set_src(s_ctx.img_obj, current_img_dsc);
            }
            bsp_display_unlock();

            // Swap buffers for next iteration (ping-pong)
            buffer_index = 1 - buffer_index;

            const TickType_t min_yield = pdMS_TO_TICKS(5);
            const TickType_t frame_period = pdMS_TO_TICKS(100);
            
            TickType_t now = xTaskGetTickCount();
            TickType_t next_wake = xLastWakeTime + frame_period;

            if (next_wake > now + min_yield) {
                vTaskDelayUntil(&xLastWakeTime, frame_period);
            } else {
                vTaskDelay(min_yield);
                xLastWakeTime = xTaskGetTickCount();
            } 
        } else {
            ESP_LOGE(TAG, "JPEG decode failed: %s", esp_err_to_name(ret));
        }
    }

    // Clean up index
    free_frame_index(index);
    s_ctx.index = NULL;

    free(in_buf);
    free(out_buf_a);
    free(out_buf_b);
    if (file_buf) free(file_buf);
    if (work_buf) free(work_buf);
    fclose(fp);
    s_ctx.playing = false;
    s_ctx.task_handle = NULL;
    ESP_LOGI(TAG, "Video playback stopped");
    vTaskDelete(NULL);
}

esp_err_t video_player_init(void)
{
    return jpeg_decoder_init();
}

esp_err_t video_player_play(const char *filename, lv_obj_t *img_obj)
{
    if (s_ctx.playing) {
        video_player_stop();
    }

    strncpy(s_ctx.filename, filename, sizeof(s_ctx.filename) - 1);
    s_ctx.img_obj = img_obj;
    s_ctx.stop_req = false;
    s_ctx.playing = true;

    xTaskCreatePinnedToCore(video_player_task, "video_player", VIDEO_PLAYER_STACK_SIZE, NULL, VIDEO_PLAYER_PRIORITY, &s_ctx.task_handle, 0);
    return ESP_OK;
}

void video_player_stop(void)
{
    if (s_ctx.playing) {
        s_ctx.stop_req = true;
        while (s_ctx.playing) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
}

bool video_player_is_playing(void)
{
    return s_ctx.playing;
}