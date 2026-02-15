#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include <string.h>
#include <ctype.h>
#include "bsp/esp-bsp.h"
#include "ui.h"
#include "ui_custom.h"
#include "elevator_api.h"
#include <time.h>
#include "nvs.h"

// Keypad variables
static lv_obj_t *keypad_popup = NULL;
static lv_obj_t *password_display = NULL;
static lv_obj_t *feedback_label = NULL;
static char entered_password[5] = "";  // Max 4 digits + null terminator

// Lock state - when true, buttons should show keypad instead of executing
static bool is_locked = false;

static post_unlock_cb_t pending_unlock_cb = NULL;
static void * pending_unlock_data = NULL;

void set_post_unlock_callback(post_unlock_cb_t cb, void *data) {
    pending_unlock_cb = cb;
    pending_unlock_data = data;
}

extern uint8_t screenmode;

static void update_time_task(void *arg)
{
    while (1) {
        time_t now;
        struct tm timeinfo;
        char time_str[16];
        char date_str[24];

        time(&now);
        localtime_r(&now, &timeinfo);

        // Format: 14:05:23
        strftime(time_str, sizeof(time_str), "%H:%M", &timeinfo);
        // Format: 31-Oct-2025
        strftime(date_str, sizeof(date_str), "%d-%b-%Y", &timeinfo);
        if(!screenmode)
        {
            if (ui_LableTime) {
                lvgl_port_lock(-1);
                lv_label_set_text(ui_LableTime, time_str);
                lvgl_port_unlock();
            }
            if (ui_LabelDate) {
                lvgl_port_lock(-1);
                lv_label_set_text(ui_LabelDate, date_str);
                lvgl_port_unlock();
            }
        }
        else if(screenmode == 1)
        {
            if (ui_LableTime2) {
                lvgl_port_lock(-1);
                lv_label_set_text(ui_LableTime2, time_str);
                lvgl_port_unlock();
            }
            if (ui_LabelDate2) {
                lvgl_port_lock(-1);
                lv_label_set_text(ui_LabelDate2, date_str);
                lvgl_port_unlock();
            }
        }
        else if(screenmode == 2)
        {
            if (ui_LableTime3) {
                lvgl_port_lock(-1);
                lv_label_set_text(ui_LableTime3, time_str);
                lvgl_port_unlock();
            }
            if (ui_LabelDate3) {
                lvgl_port_lock(-1);
                lv_label_set_text(ui_LabelDate3, date_str);
                lvgl_port_unlock();
            }
        }
        vTaskDelay(pdMS_TO_TICKS(1000)); // update every second
    }
}

void ui_start_clock(void)
{
    xTaskCreatePinnedToCore(update_time_task, "update_time_task", 4096, NULL, 5, NULL, 1);
}


/* ============================================= */
/* Lock Icon and Keypad Implementation          */
/* ============================================= */

/* Helper to close keypad popup */
static void close_keypad(void) {
    if (keypad_popup && lv_obj_is_valid(keypad_popup)) {
        lv_obj_add_flag(keypad_popup, LV_OBJ_FLAG_HIDDEN);
    }
    entered_password[0] = '\0';
    
    // Clear pending callback on close/cancel
    pending_unlock_cb = NULL;
    pending_unlock_data = NULL;
}

/* Update password display with asterisks */
static void update_password_display(void) {
    if (!password_display) return;
    
    char display[10] = "";
    size_t len = strlen(entered_password);
    for (size_t i = 0; i < len; i++) {
        strcat(display, "*");
    }
    lv_label_set_text(password_display, display);
}

/* Number button clicked */
static void keypad_number_clicked(lv_event_t * e) {
    const char *num = (const char *)lv_event_get_user_data(e);
    size_t len = strlen(entered_password);
    
    // Max 4 digits
    if (len < 4 && num) {
        entered_password[len] = num[0];
        entered_password[len + 1] = '\0';
        update_password_display();
    }
}

/* Clear button clicked */
static void keypad_clear_clicked(lv_event_t * e) {
    void *user_data = lv_event_get_user_data(e);
    
    // If called from X button (user_data is non-null), close the keypad
    if (user_data) {
        close_keypad();
        return;
    }
    
    // Otherwise, just clear the password
    entered_password[0] = '\0';
    update_password_display();
    if (feedback_label) {
        lv_label_set_text(feedback_label, "");
    }
}

/* Task to auto-close keypad after showing success */
static void auto_close_task(void *arg) {
    vTaskDelay(pdMS_TO_TICKS(1500));
    lvgl_port_lock(-1);
    close_keypad();
    lvgl_port_unlock();
    vTaskDelete(NULL);
}

/* Enter button clicked - verify password */
static void keypad_enter_clicked(lv_event_t * e) {
    if (!feedback_label) return;
    
    // Get stored password
    char stored_password[32];
    esp_err_t err = get_password(stored_password, sizeof(stored_password));
    
    if (err != ESP_OK) {
        lv_label_set_text(feedback_label, "Error!");
        lv_obj_set_style_text_color(feedback_label, lv_color_hex(0xFF0000), 0);
        return;
    }
    
    // Compare passwords
    if (strcmp(entered_password, stored_password) == 0) {
        lv_label_set_text(feedback_label, "Correct!");
        lv_obj_set_style_text_color(feedback_label, lv_color_hex(0x00FF00), 0);
        
        if (is_locked) {
            hide_lock_icon(); 
        } else {
            show_lock_icon();
        }
        
        // Auto-close after 1.5 seconds
        xTaskCreate(auto_close_task, "auto_close", 2048, NULL, 5, NULL);
        
        // Execute pending callback if set
        if (pending_unlock_cb) {
            pending_unlock_cb(pending_unlock_data);
            pending_unlock_cb = NULL;
            pending_unlock_data = NULL;
        }
    } else {
        lv_label_set_text(feedback_label, "Wrong!");
        lv_obj_set_style_text_color(feedback_label, lv_color_hex(0xFF0000), 0);
        
        // Clear password for retry
        entered_password[0] = '\0';
        update_password_display();
    }
}

/* Show keypad popup when lock is clicked */
void show_keypad(void) {
    bsp_display_lock(0);

    if (!keypad_popup || !lv_obj_is_valid(keypad_popup)) {
        keypad_popup = lv_obj_create(lv_scr_act());
        lv_obj_set_size(keypad_popup, 400, 500);
        lv_obj_center(keypad_popup);
        lv_obj_set_style_bg_color(keypad_popup, lv_color_hex(0x2E2E2E), 0);
        lv_obj_set_style_radius(keypad_popup, 12, 0);
        
        // Close button (X) in top-right corner
        lv_obj_t *close_btn = lv_button_create(keypad_popup);
        lv_obj_set_size(close_btn, 40, 40);
        lv_obj_align(close_btn, LV_ALIGN_TOP_RIGHT, -10, 10);
        lv_obj_set_style_bg_color(close_btn, lv_color_hex(0xFF0000), 0);
        lv_obj_set_style_radius(close_btn, 20, 0);
        
        lv_obj_t *close_lbl = lv_label_create(close_btn);
        lv_label_set_text(close_lbl, "X");
        lv_obj_set_style_text_font(close_lbl, &lv_font_montserrat_24, 0);
        lv_obj_center(close_lbl);
        lv_obj_add_event_cb(close_btn, keypad_clear_clicked, LV_EVENT_CLICKED, (void*)1); // Use clear handler to close
        
        // Title
        lv_obj_t *title = lv_label_create(keypad_popup);
        lv_label_set_text(title, "Enter Password");
        lv_obj_set_style_text_color(title, lv_color_hex(0xFFFFFF), 0);
        lv_obj_set_style_text_font(title, &lv_font_montserrat_24, 0);
        lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 20);
        
        // Password display
        password_display = lv_label_create(keypad_popup);
        lv_obj_set_style_text_color(password_display, lv_color_hex(0xFFFFFF), 0);
        lv_obj_set_style_text_font(password_display, &lv_font_montserrat_34, 0);
        lv_obj_align(password_display, LV_ALIGN_TOP_MID, 0, 60);
        
        // Feedback label
        feedback_label = lv_label_create(keypad_popup);
        lv_obj_set_style_text_font(feedback_label, &lv_font_montserrat_20, 0);
        lv_obj_align(feedback_label, LV_ALIGN_TOP_MID, 0, 100);
        
        // Number pad container
        lv_obj_t *numpad_container = lv_obj_create(keypad_popup);
        lv_obj_remove_style_all(numpad_container);
        lv_obj_set_size(numpad_container, 300, 280);
        lv_obj_align(numpad_container, LV_ALIGN_TOP_MID, 0, 120);
        lv_obj_set_flex_flow(numpad_container, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_set_flex_align(numpad_container, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_all(numpad_container, 5, 0);
        lv_obj_set_style_pad_row(numpad_container, 10, 0);
        lv_obj_set_style_pad_column(numpad_container, 10, 0);
        
        // Create number buttons 1-9
        static const char *numbers[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9"};
        for (int i = 0; i < 9; i++) {
            lv_obj_t *btn = lv_button_create(numpad_container);
            lv_obj_set_size(btn, 70, 50);
            lv_obj_set_style_bg_color(btn, lv_color_hex(0x4A4A4A), 0);
            
            lv_obj_t *lbl = lv_label_create(btn);
            lv_label_set_text(lbl, numbers[i]);
            lv_obj_set_style_text_font(lbl, &lv_font_montserrat_28, 0);
            lv_obj_center(lbl);
            
            lv_obj_add_event_cb(btn, keypad_number_clicked, LV_EVENT_CLICKED, (void*)numbers[i]);
        }
        
        // Button 0
        lv_obj_t *btn0 = lv_button_create(numpad_container);
        lv_obj_set_size(btn0, 70, 50);
        lv_obj_set_style_bg_color(btn0, lv_color_hex(0x4A4A4A), 0);
        lv_obj_t *lbl0 = lv_label_create(btn0);
        lv_label_set_text(lbl0, "0");
        lv_obj_set_style_text_font(lbl0, &lv_font_montserrat_28, 0);
        lv_obj_center(lbl0);
        static const char zero[] = "0";
        lv_obj_add_event_cb(btn0, keypad_number_clicked, LV_EVENT_CLICKED, (void*)zero);
        
        // Control buttons container
        lv_obj_t *ctrl_container = lv_obj_create(keypad_popup);
        lv_obj_remove_style_all(ctrl_container);
        lv_obj_set_size(ctrl_container, 350, 60);
        lv_obj_align(ctrl_container, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_obj_set_flex_flow(ctrl_container, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(ctrl_container, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        
        // Clear button
        lv_obj_t *clear_btn = lv_button_create(ctrl_container);
        lv_obj_set_size(clear_btn, 120, 50);
        lv_obj_set_style_bg_color(clear_btn, lv_color_hex(0xFF6B00), 0);
        lv_obj_t *clear_lbl = lv_label_create(clear_btn);
        lv_label_set_text(clear_lbl, "Clear");
        lv_obj_center(clear_lbl);
        lv_obj_add_event_cb(clear_btn, keypad_clear_clicked, LV_EVENT_CLICKED, NULL);
        
        // Enter button
        lv_obj_t *enter_btn = lv_button_create(ctrl_container);
        lv_obj_set_size(enter_btn, 120, 50);
        lv_obj_set_style_bg_color(enter_btn, lv_color_hex(0x00AA00), 0);
        lv_obj_t *enter_lbl = lv_label_create(enter_btn);
        lv_label_set_text(enter_lbl, "Enter");
        lv_obj_center(enter_lbl);
        lv_obj_add_event_cb(enter_btn, keypad_enter_clicked, LV_EVENT_CLICKED, NULL);
    } else {
        // Reparent if needed (e.g. screen change)
        if (lv_obj_get_parent(keypad_popup) != lv_scr_act()) {
            lv_obj_set_parent(keypad_popup, lv_scr_act());
        }
    }

    // Reset contents
    entered_password[0] = '\0';
    if(password_display) lv_label_set_text(password_display, "");
    if(feedback_label) lv_label_set_text(feedback_label, "");
    
    lv_obj_remove_flag(keypad_popup, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(keypad_popup);
    
    bsp_display_unlock();
}

/* Lock icon clicked - show keypad */
static void lock_icon_clicked(lv_event_t * e) {
    lv_event_code_t event_code = lv_event_get_code(e);
    if (event_code == LV_EVENT_CLICKED) {
        if (is_locked) {
            show_keypad();
        } else {
            show_lock_icon();
        }
    }
}

/* Show lock icon and lock all buttons */
void show_lock_icon(void) {
    is_locked = true;
    elevator_update_lockable_buttons(true);
    if (ui_Image14) {
        lvgl_port_lock(-1);
        lv_image_set_src(ui_Image14, &ui_img_2110102823); // Locked image
        lv_obj_remove_flag(ui_Image14, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_event_cb(ui_Image14, lock_icon_clicked);
        lv_obj_add_event_cb(ui_Image14, lock_icon_clicked, LV_EVENT_CLICKED, NULL);
        lvgl_port_unlock();
    }
    else if (ui_Image2) {
        lvgl_port_lock(-1);
        lv_image_set_src(ui_Image2, &ui_img_2110102823); // Locked image
        lv_obj_remove_flag(ui_Image2, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_event_cb(ui_Image2, lock_icon_clicked);
        lv_obj_add_event_cb(ui_Image2, lock_icon_clicked, LV_EVENT_CLICKED, NULL);
        lvgl_port_unlock();
    }
}

// Keeps icon visible for re-locking
void hide_lock_icon(void) {
    is_locked = false;
    elevator_update_lockable_buttons(false); 
    if (ui_Image14) {
        lvgl_port_lock(-1);
        lv_image_set_src(ui_Image14, &ui_img_unlock_png);
        lvgl_port_unlock();
    }
    else if (ui_Image2) {
        lvgl_port_lock(-1);
        lv_image_set_src(ui_Image2, &ui_img_unlock_png);
        lvgl_port_unlock();
    }
}

/* Check if system is locked */
bool is_system_locked(void) {
    return is_locked;
}