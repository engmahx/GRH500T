#ifndef ELEVATOR_API_H
#define ELEVATOR_API_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

// Global screen mode variable (0 = normal, 1 = rotated)
extern uint8_t screenmode;

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stdint.h>

/**
 * @brief Direction of elevator movement
 */
typedef enum {
    ELEVATOR_STOP = 0,
    ELEVATOR_UP,
    ELEVATOR_DOWN
} elevator_direction_t;

typedef enum {
    SCREEN_VERTICAL = 0,
    SCREEN_HORIZONTAL
} screenmode_t;

/**
 * @brief Type of media playback
 */
typedef enum {
    MEDIA_TYPE_NONE = 0,
    MEDIA_TYPE_SLIDESHOW,
    MEDIA_TYPE_VIDEO
} media_type_t;

/**
 * @brief Handle for a dynamically created floor button
 */
typedef void* elevator_button_handle_t;

/**
 * @brief Initialize the elevator system (hardware, display, UI, filesystem).
 *        This should be called once at startup.
 */
void elevator_init(void);

void elevator_set_logo_invisible(void);

// --- Dynamics Button API ---

/**
 * @brief Create a new floor button on the UI.
 * 
 * @param label The text to display on the button (e.g., "G", "1", "Lobby").
 * @param on_click Callback function to execute when the button is pressed.
 * @return elevator_button_handle_t Handle to the created button, or NULL on failure.
 */
elevator_button_handle_t elevator_add_floor_button(const char* floor_num, const char* label, void (*on_click)(void));

/**
 * @brief Remove a specific floor button.
 * 
 * @param btn Handle of the button to remove.
 */
void elevator_remove_button(elevator_button_handle_t btn);

/**
 * @brief Remove all floor buttons from the buttons container.
 */
void elevator_remove_all_buttons(void);

/**
 * @brief Set a button's disabled state.
 * 
 * @param btn Handle of the button.
 * @param disabled If true, button is disabled (grayed out, not clickable).
 */
void elevator_button_set_disabled(elevator_button_handle_t btn, bool disabled);

/**
 * @brief Set a button's checked/pressed state.
 * 
 * @param btn Handle of the button.
 * @param checked If true, button appears pressed/active.
 */
void elevator_button_set_checked(elevator_button_handle_t btn, bool checked);

/**
 * @brief Update a button's label text.
 * 
 * @param btn Handle of the button.
 * @param label New label text.
 */
void elevator_button_set_label(elevator_button_handle_t btn, const char* label);

/**
 * @brief Set whether a button should be locked when the system lock is active.
 * 
 * @param btn Handle of the button.
 * @param lockable If true, this button will be locked when the lock icon is shown.
 *                 If false, this button will always work (default).
 */
void elevator_button_set_lockable(elevator_button_handle_t btn, bool lockable);

/**
 * @brief Check if the button system is currently locked.
 * 
 * @return true if locked (buttons will show keypad on click), false if unlocked.
 */
bool elevator_is_locked(void);

/**
 * @brief Register a callback for static floor button events.
 * 
 * @param cb Callback function that receives the floor number when a static button is clicked.
 */
void elevator_register_floor_callback(void (*cb)(int floor));


// --- Status Display API ---

/**
 * @brief Update the floor number image.
 * 
 * @param floor Floor character: '1'-'9' for numeric floors, or 'A'-'G'/'a'-'g' for letter floors.
 */
void elevator_update_floor_number(const char* floor); 

/**
 * @brief Set the payload weight displayed.
 * 
 * @param weight Weight in kg.
 */
void elevator_set_weight(int weight);

/**
 * @brief Set the number of persons displayed.
 * 
 * @param count Person count.
 */
void elevator_set_person_count(int count);

/**
 * @brief Set the WiFi status icon.
 * 
 * @param wifi If true, shows connected icon; else disconnected.
 */
void elevator_set_wifi_status(bool wifi);

/**
 * @brief Set the fan animation state.
 * 
 * @param fan If true, fan spins.
 */
void elevator_set_fan(bool fan);

/**
 * @brief Control the Up arrow animation.
 * 
 * @param move If true, starts animation; else stops it.
 */
void elevator_set_up_animation(bool move);

/**
 * @brief Control the Down arrow animation.
 * 
 * @param move If true, starts animation; else stops it.
 */
void elevator_set_down_animation(bool move);

/**
 * @brief Set the system date and time.
 * 
 * Sets the ESP32's system time, which will be automatically displayed by the clock task.
 * Use this to correct the time if it's wrong.
 * 
 * @param date Date string in format "DD-MMM-YYYY" (e.g., "19-Dec-2025"), or NULL to keep current date.
 * @param time_str Time string in format "HH:MM" (e.g., "14:05"), or NULL to keep current time.
 */
void elevator_set_date_time(const char* date, const char* time_str);


// --- Media API ---

/**
 * @brief Start media playback with the specified type.
 * 
 * If another media type is currently running, it will be stopped first.
 * This provides mutual exclusion between slideshow and video playback.
 * 
 * @param type The type of media to start (MEDIA_TYPE_SLIDESHOW or MEDIA_TYPE_VIDEO).
 */
void elevator_start_media(media_type_t type);

/**
 * @brief Stop the currently running media playback.
 * 
 * This function stops whichever media is currently playing (slideshow or video)
 * and waits for the task to terminate gracefully.
 */
void elevator_stop_media(void);

/**
 * @brief Start the video playback task (and stop slideshow if running).
 * 
 * This is a convenience wrapper around elevator_start_media(MEDIA_TYPE_VIDEO).
 */
void elevator_start_video(void);

/**
 * @brief Start the slideshow task (and stop video if running).
 * 
 * This is a convenience wrapper around elevator_start_media(MEDIA_TYPE_SLIDESHOW).
 */
void elevator_start_slideshow(void);


// --- Lock Icon API ---

/**
 * @brief Show the lock icon and enable password authentication.
 * 
 * When shown, clicking the lock icon will display a keypad for password entry.
 */
void elevator_show_lock(void);

/**
 * @brief Hide the lock icon.
 */
void elevator_hide_lock(void);

/**
 * @brief Set a custom password for lock authentication.
 * 
 * @param password Password string (4 digits recommended).
 * @return ESP_OK on success, error code otherwise.
 */
esp_err_t elevator_set_lock_password(const char* password);

/**
 * @brief Rotate the screen.
 * 
 * @param mode SCREEN_VERTICAL or SCREEN_HORIZONTAL.
 */
void elevator_rotate_screen(screenmode_t mode);

/**
 * @brief maintenance mode.
 * 
 * @param mode If true, shows temp maintenance mode; else normal mode.
 */
void temp_maintenance_mode(bool mode);

/**
 * @brief Update the state of all lockable buttons based on current system lock status.
 * 
 * @param locked If true, buttons configured as lockable will show locked state.
 *               If false, they will return to default state.
 */
void elevator_update_lockable_buttons(bool locked);

// --- Theme API ---

/**
 * @brief Set UI theme preference (takes effect on next reboot).
 * 
 * @param use_dark_theme 1 for dark theme, 0 for light theme.
 * @return ESP_OK on success, error code otherwise.
 */
esp_err_t elevator_set_theme_preference(uint8_t use_dark_theme);

/**
 * @brief Toggle UI theme preference (takes effect on next reboot).
 * 
 * Switches between dark and light theme. New theme applied after reboot.
 * 
 * @return ESP_OK on success, error code otherwise.
 */
esp_err_t elevator_toggle_theme(void);

/**
 * @brief Get current theme preference.
 * 
 * @return uint8_t 1 for dark theme, 0 for light theme.
 */
uint8_t elevator_get_theme_preference(void);


#ifdef __cplusplus
}
#endif

#endif // ELEVATOR_API_H
