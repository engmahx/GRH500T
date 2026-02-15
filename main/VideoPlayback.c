#include "esp_log.h"
#include "bsp/esp-bsp.h"
#include "ui.h"
#include "lvgl.h"
#include "freertos/FreeRTOS.h"
#include "video_player.h"
#include <sys/unistd.h>
#include <sys/stat.h>
#include <dirent.h>

static const char *TAG = "VIDEO_TASK";

extern uint8_t screenmode;

void video_playback_task(void *arg)
{
    // Get the stop flag from argument
    volatile bool *stop_flag = (volatile bool *)arg;
    const char * video_files[] = { "/sdcard/video.mjpeg", "/sdcard/video.avi" };
    const char * selected_file = NULL;

    // Check which file exists
    for (int i = 0; i < 2; i++) {
        FILE *f = fopen(video_files[i], "r");
        if (f) {
            fclose(f);
            selected_file = video_files[i];
            break;
        }
    }

    if (!selected_file) {
        ESP_LOGE(TAG, "No video file found (checked /sdcard/video.mjpeg, /sdcard/video.avi)");
        
        // Debug: List files in /sdcard
        DIR *dir = opendir("/sdcard");
        if (dir) {
            struct dirent *entry;
            while ((entry = readdir(dir)) != NULL) {
                ESP_LOGI(TAG, "Found in /sdcard: %s", entry->d_name);
            }
            closedir(dir);
        } else {
            ESP_LOGE(TAG, "Failed to open /sdcard directory");
        }

        vTaskDelete(NULL);
        return;
    }

    // Wait for UI to be ready
    vTaskDelay(pdMS_TO_TICKS(2000));

    ESP_LOGI(TAG, "Starting video playback task...");
    if(!screenmode)
    {
        if (uic_Slideshow) 
        {
            video_player_init();
            video_player_play(selected_file, uic_Slideshow);
        
        while(1) 
        {
            // Check stop flag
            if (stop_flag && *stop_flag) {
                ESP_LOGI(TAG, "Stop flag detected, stopping video playback");
                video_player_stop();
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
        } 
    else 
    {
        ESP_LOGE(TAG, "uic_Slideshow is NULL, cannot play video");
    }   
    }
    else if (screenmode == 1)
    {
     if (ui_Slideshow2) {
        video_player_init();
        video_player_play(selected_file, ui_Slideshow2);
        
        while(1) {
            // Check stop flag
            if (stop_flag && *stop_flag) {
                ESP_LOGI(TAG, "Stop flag detected, stopping video playback");
                video_player_stop();
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    } 
    else 
    {
        ESP_LOGE(TAG, "ui_Slideshow2 is NULL, cannot play video");
    }   
    }
    else if (screenmode == 2)
    {
     if (ui_Slideshow3) {
        video_player_init();
        video_player_play(selected_file, ui_Slideshow3);
        
        while(1) {
            // Check stop flag
            if (stop_flag && *stop_flag) {
                ESP_LOGI(TAG, "Stop flag detected, stopping video playback");
                video_player_stop();
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    } 
    else 
    {
        ESP_LOGE(TAG, "ui_Slideshow3 is NULL, cannot play video");
    }   
    }
    
    ESP_LOGI(TAG, "Video playback task exiting");
    
    // Clear task handle in elevator_api.c by accessing the extern variable
    extern TaskHandle_t video_task_handle;
    video_task_handle = NULL;
    
    vTaskDelete(NULL);
}
