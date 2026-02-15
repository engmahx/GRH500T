#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "lvgl.h"

/**
 * @brief Initialize the video player resources
 * 
 * @return esp_err_t ESP_OK on success
 */
esp_err_t video_player_init(void);

/**
 * @brief Play a video file on the specified LVGL image object
 * 
 * @param filename Path to the MJPEG video file
 * @param img_obj LVGL image object to display the video on
 * @return esp_err_t ESP_OK on success
 */
esp_err_t video_player_play(const char *filename, lv_obj_t *img_obj);

/**
 * @brief Stop the currently playing video
 */
void video_player_stop(void);

/**
 * @brief Check if a video is currently playing
 * 
 * @return true if playing, false otherwise
 */
bool video_player_is_playing(void);
