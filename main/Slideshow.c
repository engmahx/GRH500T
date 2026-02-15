#include "esp_log.h"
#include "bsp/esp-bsp.h"
#include "ui.h"
#include "lvgl.h"
#include "freertos/FreeRTOS.h"
#include "lodepng.h"
#include <dirent.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>

static const char *TAG = "SLIDESHOW";

extern uint8_t screenmode;

static void convert_color_depth(uint8_t * img_p, uint32_t px_cnt)
{
    lv_color32_t * img_argb = (lv_color32_t *)img_p;
    uint32_t i;
    for(i = 0; i < px_cnt; i++) {
        uint8_t blue = img_argb[i].blue;
        img_argb[i].blue = img_argb[i].red;
        img_argb[i].red = blue;
    }
}

static lv_image_dsc_t * decode_image(const char * filename)
{
    unsigned error;
    unsigned char * image = 0;
    unsigned width, height;

    error = lodepng_decode32_file(&image, &width, &height, filename);
    if(error) {
        ESP_LOGE(TAG, "error %u: %s", error, lodepng_error_text(error));
        return NULL;
    }

    convert_color_depth(image, width * height);

    lv_image_dsc_t * dsc = malloc(sizeof(lv_image_dsc_t));
    if (!dsc) {
        free(image);
        return NULL;
    }
    
    // Initialize the header manually as it's a const field in the struct
    lv_image_header_t header = {0};
    header.cf = LV_COLOR_FORMAT_ARGB8888;
    header.w = width;
    header.h = height;
    
    // Cast away const to set the header
    memcpy((void*)&dsc->header, &header, sizeof(lv_image_header_t));
    
    dsc->data_size = width * height * 4;
    dsc->data = image;

    return dsc;
}

// List contents of /sdcard/ for debugging
static void list_sdcard_contents(void)
{
    ESP_LOGI(TAG, "========== SD Card Contents ==========");
    DIR *dir = opendir("/sdcard");
    if (dir) {
        struct dirent *entry;
        int count = 0;
        while ((entry = readdir(dir)) != NULL) {
            if (entry->d_type == DT_DIR) {
                ESP_LOGI(TAG, "  📁 %s (directory)", entry->d_name);
            } else {
                ESP_LOGI(TAG, "  📄 %s (file)", entry->d_name);
            }
            count++;
        }
        closedir(dir);
        ESP_LOGI(TAG, "Total items found: %d", count);
    } else {
        ESP_LOGE(TAG, "Failed to open /sdcard directory!");
    }
    ESP_LOGI(TAG, "======================================");
}

void check_and_load_background(void)
{
    const char *bg_path = "/sdcard/background/background.png";
    const char *Vbg_path = "S:/background/background.png";
    
    ESP_LOGI(TAG, "Attempting to load background from: %s", bg_path);
    
    // Check if file exists first to avoid error logs from lodepng if missing
    FILE *f = fopen(bg_path, "r");
    if (f) {
        fclose(f);
        ESP_LOGI(TAG, "✓ Found background image at %s", bg_path);
        
        // Decode image (this might take a moment, but we are at startup)
        lv_image_dsc_t * bg_dsc = decode_image(Vbg_path);
        
        if (bg_dsc) {
            lvgl_port_lock(-1);
            if (!screenmode) {
                if (ui_Screen1) {
                    lv_obj_set_style_bg_image_src(ui_Screen1, bg_dsc, LV_PART_MAIN | LV_STATE_DEFAULT);
                }
            } else if (screenmode == 1) {
                 if (ui_Screen2) {
                    lv_obj_set_style_bg_image_src(ui_Screen2, bg_dsc, LV_PART_MAIN | LV_STATE_DEFAULT);
                }
            } else if (screenmode == 2) {
                if (ui_Screen3) {
                    lv_obj_set_style_bg_image_src(ui_Screen3, bg_dsc, LV_PART_MAIN | LV_STATE_DEFAULT);
                }
            }            
            lvgl_port_unlock();
            ESP_LOGI(TAG, "✓ Background loaded and applied successfully");
        } else {
            ESP_LOGE(TAG, "✗ Failed to decode background image");
        }
    } else {
        ESP_LOGE(TAG, "✗ File not found: %s (errno: %d)", bg_path, errno);
        ESP_LOGI(TAG, "Tip: Check that /sdcard/background/ folder exists and contains background.png");
        
        // List what's actually on the SD card
        list_sdcard_contents();
        
        // Let's also check if the directory exists
        DIR *dir = opendir("/sdcard/background");
        if (dir) {
            ESP_LOGI(TAG, "✓ Directory /sdcard/background/ exists");
            closedir(dir);
        } else {
            ESP_LOGE(TAG, "✗ Directory /sdcard/background/ does not exist!");
        }
    }
}


void slideshow_task(void *arg)
{
    // Get the stop flag from argument
    volatile bool *stop_flag = (volatile bool *)arg;
    
    const char *vfs_path = "/sdcard/Slideshow/";
    const char *lv_path_prefix = "S:/Slideshow/";
    char **file_paths = NULL;
    int images_count = 0;
    int max_images = 100; // Maximum number of images to scan

    // Allocate memory for file paths array
    file_paths = (char **)malloc(max_images * sizeof(char *));
    if (!file_paths) {
        ESP_LOGE(TAG, "Failed to allocate memory for file paths");
        vTaskDelete(NULL);
        return;
    }

    // Scan directory for PNG images
    DIR *dir = opendir(vfs_path);
    if (dir) {
        struct dirent *entry;
        while ((entry = readdir(dir)) != NULL && images_count < max_images) {
            // Check if file ends with .png (case insensitive)
            size_t len = strlen(entry->d_name);
            if (len > 4) {
                const char *ext = entry->d_name + len - 4;
                if (strcasecmp(ext, ".png") == 0) {
                    // Allocate memory for path used by lodepng (with S:/ prefix)
                    file_paths[images_count] = (char *)malloc(strlen(lv_path_prefix) + strlen(entry->d_name) + 1);
                    if (file_paths[images_count]) {
                        sprintf(file_paths[images_count], "%s%s", lv_path_prefix, entry->d_name);
                        ESP_LOGI(TAG, "Found image (LVGL path): %s", file_paths[images_count]);
                        images_count++;
                    }
                }
            }
        }
        closedir(dir);
    } else {
        ESP_LOGE(TAG, "Failed to open directory: %s", vfs_path);
    }

    if (images_count == 0) {
        ESP_LOGW(TAG, "No PNG images found in %s", vfs_path);
        free(file_paths);
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "Found %d images in slideshow", images_count);

    uint32_t i = 0;
    lv_image_dsc_t * current_dsc = NULL;

    while (1)
    {
        if(!screenmode)
        {
            if (uic_Slideshow) {
            // 1. Decode next image in background (NO LOCK)
            ESP_LOGI(TAG, "Decoding %s...", file_paths[i]);
            lv_image_dsc_t * new_dsc = decode_image(file_paths[i]);

            if (new_dsc) {
                // 2. Update UI (WITH LOCK)
                lvgl_port_lock(-1);
                lv_image_set_src(uic_Slideshow, new_dsc);
                lvgl_port_unlock();

                ESP_LOGI(TAG, "Changed to image %d of %d", i + 1, images_count);

                if (current_dsc) {
                    // Free the data buffer and the descriptor
                    free((void*)current_dsc->data);
                    free(current_dsc);
                }
                current_dsc = new_dsc;
            } else {
                ESP_LOGE(TAG, "Failed to decode %s", file_paths[i]);
            }
        } 
        else
        {
            ESP_LOGW("Slideshow", "uic_Slideshow became NULL while running");
        }
        }
        else if (screenmode == 1)
        {
            if (ui_Slideshow2) {
            // 1. Decode next image in background (NO LOCK)
            ESP_LOGI(TAG, "Decoding %s...", file_paths[i]);
            lv_image_dsc_t * new_dsc = decode_image(file_paths[i]);

            if (new_dsc) {
                // 2. Update UI (WITH LOCK)
                lvgl_port_lock(-1);
                lv_image_set_src(ui_Slideshow2, new_dsc);
                lvgl_port_unlock();

                ESP_LOGI(TAG, "Changed to image %d of %d", i + 1, images_count);

                if (current_dsc) {
                    // Free the data buffer and the descriptor
                    free((void*)current_dsc->data);
                    free(current_dsc);
                }
                current_dsc = new_dsc;
            } else {
                ESP_LOGE(TAG, "Failed to decode %s", file_paths[i]);
            }
        } 
        else
        {
            ESP_LOGW("Slideshow", "ui_Slideshow2 became NULL while running");
        }
        }
        else if (screenmode == 2)
        {
            if (ui_Slideshow3) {
            // 1. Decode next image in background (NO LOCK)
            ESP_LOGI(TAG, "Decoding %s...", file_paths[i]);
            lv_image_dsc_t * new_dsc = decode_image(file_paths[i]);

            if (new_dsc) {
                // 2. Update UI (WITH LOCK)
                lvgl_port_lock(-1);
                lv_image_set_src(ui_Slideshow3, new_dsc);
                lvgl_port_unlock();

                ESP_LOGI(TAG, "Changed to image %d of %d", i + 1, images_count);

                if (current_dsc) {
                    // Free the data buffer and the descriptor
                    free((void*)current_dsc->data);
                    free(current_dsc);
                }
                current_dsc = new_dsc;
            } else {
                ESP_LOGE(TAG, "Failed to decode %s", file_paths[i]);
            }
        } 
        else
        {
            ESP_LOGW("Slideshow", "ui_Slideshow3 became NULL while running");
        }
        }
        i = (i + 1) % images_count;
        
        // Check stop flag before delay
        if (stop_flag && *stop_flag) {
            ESP_LOGI(TAG, "Stop flag detected, exiting slideshow task");
            break;
        }
        
        vTaskDelay(pdMS_TO_TICKS(3000));
        
        // Check stop flag after delay
        if (stop_flag && *stop_flag) {
            ESP_LOGI(TAG, "Stop flag detected, exiting slideshow task");
            break;
        }
    }
    
    // Cleanup before exiting
    ESP_LOGI(TAG, "Slideshow task cleaning up...");
    
    if (current_dsc) {
        free((void*)current_dsc->data);
        free(current_dsc);
    }
    
    if (file_paths) {
        for (int i = 0; i < images_count; i++) {
            if (file_paths[i]) {
                free(file_paths[i]);
            }
        }
        free(file_paths);
    }
    
    ESP_LOGI(TAG, "Slideshow task exiting");
    
    // Clear task handle in elevator_api.c by accessing the extern variable
    extern TaskHandle_t slideshow_task_handle;
    slideshow_task_handle = NULL;
    vTaskDelete(NULL);
}