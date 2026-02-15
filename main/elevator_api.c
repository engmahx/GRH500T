#include "elevator_api.h"
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_err.h"
#include "lvgl.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "bsp/touch.h"
#include "spiffs.h"
#include "ui.h"
#include "ui_custom.h"
#include "sdcard.h"
#include "Slideshow.h"
#include "nvs.h"
#include "lv_lodepng.h"
#include "VideoPlayback.h"
#include "uart_manager.h"
#include "ui_theme.h"  // Theme support

static const char *TAG = "ElevatorAPI";

// Internal state
uint8_t screenmode = 0; 
static void (*global_floor_callback)(int floor) = NULL;

typedef struct {
    void (*on_click)(void);
    char *floor_num;
} elevator_button_data_t;


// Media task management (accessible as extern from task functions)
TaskHandle_t slideshow_task_handle = NULL;
TaskHandle_t video_task_handle = NULL;
static media_type_t current_media_type = MEDIA_TYPE_NONE;
static volatile bool stop_slideshow_flag = false;
static volatile bool stop_video_flag = false;

static void static_floor_btn_handler(lv_event_t * e)
{
    int floor = (int)(intptr_t)lv_event_get_user_data(e);
    if (global_floor_callback) {
        global_floor_callback(floor);
    }
}

typedef struct {
    esp_lcd_touch_handle_t  handle;
    lv_indev_t              *indev;
    struct {
        float x;
        float y;
    } scale;
} lvgl_port_touch_ctx_t;

static void lvgl_touch_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    lvgl_port_touch_ctx_t *ctx = (lvgl_port_touch_ctx_t *)lv_indev_get_driver_data(indev);
    if (!ctx || !ctx->handle) return;
    
    esp_lcd_touch_handle_t tp = ctx->handle;
    uint16_t x[1], y[1];
    uint8_t count = 0;

    esp_lcd_touch_read_data(tp);
    bool pressed = esp_lcd_touch_get_coordinates(tp, x, y, NULL, &count, 1);

    if (pressed && count > 0) {
        data->state = LV_INDEV_STATE_PRESSED;
        data->point.x = 800 - x[0];
        data->point.y = 1280 - y[0];
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

// --- Initialization ---

void elevator_init(void)
{
    ESP_LOGI(TAG, "Initializing Elevator System...");

    init_nvs();
    if (get_flag("boot_mode", &screenmode) == ESP_OK) {
        printf("Boot mode = %d\n", screenmode);
    } else {
        save_flag("boot_mode", 0);
        printf("Boot mode not found\n");
    }

    bsp_display_cfg_t cfg = {
        .lvgl_port_cfg = ESP_LVGL_PORT_INIT_CONFIG(),
        .buffer_size = 800*1280,
        .double_buffer = true,
        .flags = {
            .buff_dma = true,
            .buff_spiram = true,
            .sw_rotate = true,
        }
    };
    lv_display_t *display = bsp_display_start_with_config(&cfg);
    
    get_flag("boot_mode", &screenmode);
    bsp_display_lock(0);
    if(!screenmode || screenmode == 2) {
        lv_display_set_rotation(display, LV_DISPLAY_ROTATION_180);
    } else {
        lv_display_set_rotation(display, LV_DISPLAY_ROTATION_90);
    }
    bsp_display_backlight_on();
    ESP_LOGI(TAG, "Display initialized");

    lv_indev_t *indev = bsp_display_get_input_dev();
    if (indev) {
        lv_indev_set_read_cb(indev, lvgl_touch_read_cb);
    }

    vTaskDelay(pdMS_TO_TICKS(500));
    sdcard_mount();
    spiffs_init();

    lv_lodepng_init();
    ui_init(screenmode);
    // Check for custom background on SD card
    check_and_load_background();

    bsp_display_unlock();
    
    
    ui_start_clock();

    ESP_LOGI(TAG, "Elevator System Initialized");
}

void elevator_set_logo_invisible()
{
    bsp_display_lock(0);
    if(ui_LogoContainer)
    {
        lv_obj_add_flag(ui_LogoContainer, LV_OBJ_FLAG_HIDDEN);
    }
    else if(ui_LogoContainer2)
    {
        lv_obj_add_flag(ui_LogoContainer2, LV_OBJ_FLAG_HIDDEN);
    }
    else if(ui_LogoContainer3)
    {
        lv_obj_add_flag(ui_LogoContainer3, LV_OBJ_FLAG_HIDDEN);
    }
    bsp_display_unlock();
}

void elevator_register_floor_callback(void (*cb)(int floor))
{
    global_floor_callback = cb;
}


static void execute_button_action(lv_obj_t *btn) {
    elevator_button_data_t *data = (elevator_button_data_t *)lv_obj_get_user_data(btn);
    if (data) {
        // Send UART command for button press
        if (data->floor_num) {
            uart_send_button_press(data->floor_num);
        } else {
            // Fallback to label if floor_num is not provided
            lv_obj_t *label_obj = ui_comp_get_child(btn, UI_COMP_METALLICBUTTON_LABELG);
            if (label_obj) {
                const char * label_text = lv_label_get_text(label_obj);
                if (label_text) {
                     uart_send_button_press(label_text);
                }
            }
        }
        
        if (data->on_click) {
            data->on_click();
        }
    }
}

static void retry_button_action(void *data) {
    if (data) {
        execute_button_action((lv_obj_t*)data);
    }
}

static void internal_button_click_handler(lv_event_t * e)
{
    lv_obj_t *btn = lv_event_get_target(e);
    elevator_button_data_t *data = (elevator_button_data_t *)lv_obj_get_user_data(btn);
    
    // If button is in locked state (USER_1), show keypad
    if (lv_obj_has_state(btn, LV_STATE_USER_1)) {
        set_post_unlock_callback(retry_button_action, btn);
        show_keypad();
        return;
    }
    
    execute_button_action(btn);
}

static void internal_button_delete_handler(lv_event_t * e)
{
    lv_obj_t *btn = lv_event_get_target(e);
    elevator_button_data_t *data = (elevator_button_data_t *)lv_obj_get_user_data(btn);
    if (data) {
        if (data->floor_num) {
            free(data->floor_num);
        }
        free(data);
    }
}


elevator_button_handle_t elevator_add_floor_button(const char* floor_num, const char* label,  void (*on_click)(void))
{
    if (!uic_ButtonsContainer && !ui_ButtonsContainer2) {
        ESP_LOGE(TAG, "Buttons container not initialized!");
        return NULL;
    }

    lv_obj_t *container = uic_ButtonsContainer ? uic_ButtonsContainer : ui_ButtonsContainer2;
    
    bsp_display_lock(0);
    
    // Create MetallicButton
    lv_obj_t *btn = ui_MetallicButton_create(container);
    
    // Set Label
    lv_obj_t *label_obj = ui_comp_get_child(btn, UI_COMP_METALLICBUTTON_LABELG);
    if (label_obj) {
        lv_label_set_text(label_obj, label);
    }

    // Set Floor Number Label
    lv_obj_t *floor_label_obj = ui_comp_get_child(btn, UI_COMP_METALLICBUTTON_FLOORNUMBERLABEL);
    if (floor_label_obj) {
        lv_label_set_text(floor_label_obj, floor_num ? floor_num : "");
    }

    
    // Create and set button data
    elevator_button_data_t *data = (elevator_button_data_t *)malloc(sizeof(elevator_button_data_t));
    if (data) {
        data->on_click = on_click;
        data->floor_num = floor_num ? strdup(floor_num) : NULL;
        lv_obj_set_user_data(btn, data);
        
        // Add events
        lv_obj_add_event_cb(btn, internal_button_click_handler, LV_EVENT_CLICKED, NULL);
        lv_obj_add_event_cb(btn, internal_button_delete_handler, LV_EVENT_DELETE, NULL);
    }
    
    bsp_display_unlock();
    return (elevator_button_handle_t)btn;
}


void elevator_remove_button(elevator_button_handle_t btn)
{
    if (btn) {
        bsp_display_lock(0);
        lv_obj_del((lv_obj_t*)btn);
        bsp_display_unlock();
    }
}

void elevator_remove_all_buttons(void)
{
    if (uic_ButtonsContainer) {
        bsp_display_lock(0);
        lv_obj_clean(uic_ButtonsContainer);
        bsp_display_unlock();
    }
    else if(ui_ButtonsContainer2){
        bsp_display_lock(0);
        lv_obj_clean(ui_ButtonsContainer2);
        bsp_display_unlock();
    }
}

void elevator_button_set_disabled(elevator_button_handle_t btn, bool disabled)
{
    if (!btn) return;
    bsp_display_lock(0);
    if (disabled) {
        lv_obj_add_state((lv_obj_t*)btn, LV_STATE_DISABLED);
    } else {
        lv_obj_remove_state((lv_obj_t*)btn, LV_STATE_DISABLED);
    }
    bsp_display_unlock();
}

void elevator_button_set_checked(elevator_button_handle_t btn, bool checked)
{
    if (!btn) return;
    bsp_display_lock(0);
    if (checked) {
        lv_obj_add_state((lv_obj_t*)btn, LV_STATE_CHECKED);
    } else {
        lv_obj_remove_state((lv_obj_t*)btn, LV_STATE_CHECKED);
    }
    bsp_display_unlock();
}

void elevator_button_set_label(elevator_button_handle_t btn, const char* label)
{
    if (!btn || !label) return;
    bsp_display_lock(0);
    lv_obj_t *label_obj = ui_comp_get_child((lv_obj_t*)btn, UI_COMP_METALLICBUTTON_LABELG);
    if (label_obj) {
        lv_label_set_text(label_obj, label);
    }
    bsp_display_unlock();
}

void elevator_button_set_lockable(elevator_button_handle_t btn, bool lockable)
{
    if (!btn) return;
    bsp_display_lock(0);
    if (lockable) {
        lv_obj_add_state((lv_obj_t*)btn, LV_STATE_USER_2); // Mark as lockable
        
        // If system is currently locked, also set the locked state (USER_1) immediately
        if (elevator_is_locked()) {
            lv_obj_add_state((lv_obj_t*)btn, LV_STATE_USER_1);
        } else {
            lv_obj_remove_state((lv_obj_t*)btn, LV_STATE_USER_1);
        }
    } else {
        lv_obj_remove_state((lv_obj_t*)btn, LV_STATE_USER_2); // Unmark as lockable
        lv_obj_remove_state((lv_obj_t*)btn, LV_STATE_USER_1); // Remove locked state
    }
    bsp_display_unlock();
}

void elevator_update_lockable_buttons(bool locked)
{
    void update_container(lv_obj_t * container) {
        if (!container) return;
        
        uint32_t count = lv_obj_get_child_count(container);
        for (uint32_t i = 0; i < count; i++) {
            lv_obj_t * child = lv_obj_get_child(container, i);
            if (lv_obj_has_state(child, LV_STATE_USER_2)) {
                if (locked) {
                    lv_obj_add_state(child, LV_STATE_USER_1);
                } else {
                    lv_obj_remove_state(child, LV_STATE_USER_1);
                }
            }
        }
    }

    bsp_display_lock(0);
    if(uic_ButtonsContainer)
    update_container(uic_ButtonsContainer);
    else if(ui_ButtonsContainer2)
    update_container(ui_ButtonsContainer2);
    bsp_display_unlock();
}

bool elevator_is_locked(void)
{
    return is_system_locked();
}

// --- Status API ---

static const void * get_floor_image(char c)
{
    // Number images array for floors 1-9
    static const void * num_imgs[] = {
        &ui_img_num1_png, &ui_img_num2_png, &ui_img_num3_png,
        &ui_img_num4_png, &ui_img_num5_png, &ui_img_num6_png,
        &ui_img_num7_png, &ui_img_num8_png, &ui_img_num9_png};

    // Letter images array for floors A-G
    static const void * letter_imgs[] = {
        &ui_img_a_png, &ui_img_b_png, &ui_img_c_png, &ui_img_d_png,
        &ui_img_e_png, &ui_img_f_png, &ui_img_g_png};

    if(c >= '1' && c <= '9') return num_imgs[c - '1'];
    if(c == '0') return &ui_img_number_0_png;
    if(c >= 'A' && c <= 'G') return letter_imgs[c - 'A'];
    if(c >= 'a' && c <= 'g') return letter_imgs[c - 'a'];
    
    // Additional letters
    char upper_c = (c >= 'a' && c <= 'z') ? (c - 'a' + 'A') : c;
    
    switch(upper_c) {
        case 'H': return &ui_img_h_png;
        case 'J': return &ui_img_j_png;
        case 'L': return &ui_img_l_png;
        case 'N': return &ui_img_n_png;
        case 'O': return &ui_img_o_png;
        case 'P': return &ui_img_p_png;
        case 'R': return &ui_img_r_png;
        case 'U': return &ui_img_u_png;
    }
    
    return NULL;
}

void elevator_update_floor_number(const char* floor)
{
    if(!uic_NumberImage && !ui_NumberImage2 && !ui_NumberImage3)
        return;
    if(!floor || floor[0] == '\0')
        return;

    const void * img1 = NULL;
    const void * img2 = NULL;
    int len = strlen(floor);

    img1 = get_floor_image(floor[0]);
    if(len > 1) {
        img2 = get_floor_image(floor[1]);
    }

    bsp_display_lock(0);
    // Handle first character
    if(img1) {
        if(uic_NumberImage) lv_image_set_src(uic_NumberImage, img1);
        else if(ui_NumberImage2) lv_image_set_src(ui_NumberImage2, img1);
        else if(ui_NumberImage3) lv_image_set_src(ui_NumberImage3, img1);
    }

    // Handle second character and visibility
    if(len > 1 && img2) {
        if(uic_numberImageTenth) {
            lv_image_set_src(uic_numberImageTenth, img2);
            lv_obj_remove_flag(uic_numberImageTenth, LV_OBJ_FLAG_HIDDEN);
        } else if(ui_numberImageTenth2) {
            lv_image_set_src(ui_numberImageTenth2, img2);
            lv_obj_remove_flag(ui_numberImageTenth2, LV_OBJ_FLAG_HIDDEN);
        } else if(ui_numberImageTenth3) {
            lv_image_set_src(ui_numberImageTenth3, img2);
            lv_obj_remove_flag(ui_numberImageTenth3, LV_OBJ_FLAG_HIDDEN);
        }
    } else {
        if(uic_numberImageTenth) lv_obj_add_flag(uic_numberImageTenth, LV_OBJ_FLAG_HIDDEN);
        else if(ui_numberImageTenth2) lv_obj_add_flag(ui_numberImageTenth2, LV_OBJ_FLAG_HIDDEN);
        else if(ui_numberImageTenth3) lv_obj_add_flag(ui_numberImageTenth3, LV_OBJ_FLAG_HIDDEN);
    }
    bsp_display_unlock();
}

void elevator_set_weight(int weight)
{
    if (uic_labelWeight) {
        bsp_display_lock(0);
        char buf[16];
        snprintf(buf, sizeof(buf), "%d", weight);
        lv_label_set_text(uic_labelWeight, buf);
        bsp_display_unlock();
    }
    else if(ui_labelWeight4){
        bsp_display_lock(0);
        char buf[16];
        snprintf(buf, sizeof(buf), "%d", weight);
        lv_label_set_text(ui_labelWeight4, buf);
        bsp_display_unlock();
    }
    else if(ui_labelWeight6){
        bsp_display_lock(0);
        char buf[16];
        snprintf(buf, sizeof(buf), "%d", weight);
        lv_label_set_text(ui_labelWeight6, buf);
        bsp_display_unlock();
    }
}

void elevator_set_person_count(int count)
{
    if (ui_labelWeight1) { // ui_labelWeight1 seems to be the person count label based on "10 Persons" text
        bsp_display_lock(0);
        char buf[32];
        snprintf(buf, sizeof(buf), "%d Persons", count);
        lv_label_set_text(ui_labelWeight1, buf);
        bsp_display_unlock();
    }else if(ui_labelWeight2){
        bsp_display_lock(0);
        char buf[32];
        snprintf(buf, sizeof(buf), "%d Persons", count);
        lv_label_set_text(ui_labelWeight2, buf);
        bsp_display_unlock();
    }
    else if(ui_labelWeight3){
        bsp_display_lock(0);
        char buf[32];
        snprintf(buf, sizeof(buf), "%d Persons", count);
        lv_label_set_text(ui_labelWeight3, buf);
        bsp_display_unlock();
    }
}


void elevator_set_fan(bool fan)
{
    if (uic_fanIcon) {
        bsp_display_lock(0);
        if (fan) {
            ROTATE_Animation(uic_fanIcon, 0);
        } else {
            ROTATE_Animation_Stop(uic_fanIcon);
        }
        bsp_display_unlock();
    }
    else if(ui_fanIcon2){
        bsp_display_lock(0);
        if (fan) {
            ROTATE_Animation(ui_fanIcon2, 0);
        } else {
            ROTATE_Animation_Stop(ui_fanIcon2);
        }
        bsp_display_unlock();
    }
}

void elevator_set_up_animation(bool move)
{
    bsp_display_lock(0);
    if(move)
    {
        if(ui_ArrowUp){
            _ui_flag_modify(ui_ArrowUp, LV_OBJ_FLAG_HIDDEN, _UI_MODIFY_FLAG_REMOVE);
            MoveUp_Animation(ui_ArrowUp,0);
        }
        else if(ui_ArrowUp2){
            _ui_flag_modify(ui_ArrowUp2, LV_OBJ_FLAG_HIDDEN, _UI_MODIFY_FLAG_REMOVE);
            MoveUp_Animation(ui_ArrowUp2,0);
        }
        else if(ui_ArrowUp3){
            _ui_flag_modify(ui_ArrowUp3, LV_OBJ_FLAG_HIDDEN, _UI_MODIFY_FLAG_REMOVE);
            MoveUp_Animation(ui_ArrowUp3,0);
        }
    }
    else
    {
        if(ui_ArrowUp){
            _ui_flag_modify(ui_ArrowUp, LV_OBJ_FLAG_HIDDEN, _UI_MODIFY_FLAG_ADD);
            MoveUp_Animation_Stop(ui_ArrowUp);
        }
        else if(ui_ArrowUp2){
            _ui_flag_modify(ui_ArrowUp2, LV_OBJ_FLAG_HIDDEN, _UI_MODIFY_FLAG_ADD);
            MoveUp_Animation_Stop(ui_ArrowUp2);
        }
        else if(ui_ArrowUp3){
            _ui_flag_modify(ui_ArrowUp3, LV_OBJ_FLAG_HIDDEN, _UI_MODIFY_FLAG_ADD);
            MoveUp_Animation_Stop(ui_ArrowUp3);
        }
    }
    bsp_display_unlock();
}

void elevator_set_down_animation(bool move)
{
    bsp_display_lock(0);
    if(move)
    {
        if(ui_ArrowDown){
            _ui_flag_modify(ui_ArrowDown, LV_OBJ_FLAG_HIDDEN, _UI_MODIFY_FLAG_REMOVE);
            MoveDown_Animation(ui_ArrowDown,0);
        }
        else if(ui_ArrowDown2){
            _ui_flag_modify(ui_ArrowDown2, LV_OBJ_FLAG_HIDDEN, _UI_MODIFY_FLAG_REMOVE);
            MoveDown_Animation(ui_ArrowDown2,0);
        }
        else if(ui_ArrowDown3){
            _ui_flag_modify(ui_ArrowDown3, LV_OBJ_FLAG_HIDDEN, _UI_MODIFY_FLAG_REMOVE);
            MoveDown_Animation(ui_ArrowDown3,0);
        }
    }
    else
    {
        if(ui_ArrowDown){
            _ui_flag_modify(ui_ArrowDown, LV_OBJ_FLAG_HIDDEN, _UI_MODIFY_FLAG_ADD);
            MoveDown_Animation_Stop(ui_ArrowDown);
        }
        else if(ui_ArrowDown2){
            _ui_flag_modify(ui_ArrowDown2, LV_OBJ_FLAG_HIDDEN, _UI_MODIFY_FLAG_ADD);
            MoveDown_Animation_Stop(ui_ArrowDown2);
        }
        else if(ui_ArrowDown3){
            _ui_flag_modify(ui_ArrowDown3, LV_OBJ_FLAG_HIDDEN, _UI_MODIFY_FLAG_ADD);
            MoveDown_Animation_Stop(ui_ArrowDown3);
        }
    }
    bsp_display_unlock();
}

void elevator_set_wifi_status(bool wifi)
{
    bsp_display_lock(0);
    if (uic_wifiConnected && ui_wifiDisconnected) {
        if (wifi) {
            lv_obj_remove_flag(uic_wifiConnected, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(ui_wifiDisconnected, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(uic_wifiConnected, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(ui_wifiDisconnected, LV_OBJ_FLAG_HIDDEN);
        }
    }
    else if(ui_wifiConnected2 && ui_wifiDisconnected2){
        if (wifi) {
            lv_obj_remove_flag(ui_wifiConnected2, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(ui_wifiDisconnected2, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(ui_wifiConnected2, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(ui_wifiDisconnected2, LV_OBJ_FLAG_HIDDEN);
        }
    }
    else if(ui_wifiConnected3 && ui_wifiDisconnected3){
        if (wifi) {
            lv_obj_remove_flag(ui_wifiConnected3, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(ui_wifiDisconnected3, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(ui_wifiConnected3, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(ui_wifiDisconnected3, LV_OBJ_FLAG_HIDDEN);
        }
    }
    bsp_display_unlock();
}

void elevator_set_date_time(const char* date, const char* time_str)
{   
    if (!date && !time_str) return;
    
    struct tm timeinfo = {0};
    time_t current_time;
    current_time = time(NULL);
    localtime_r(&current_time, &timeinfo); // Start with current time
    
    // Parse date if provided
    if (date) {
        int day, month, year;
        
        // Try ISO format first: "YYYY-MM-DD" e.g. "2025-12-29"
        if (sscanf(date, "%d-%d-%d", &year, &month, &day) == 3) {
            timeinfo.tm_mday = day;
            timeinfo.tm_mon = month - 1; // tm_mon is 0-11
            timeinfo.tm_year = year - 1900;
        }
        else {
            // Try existing format: "DD-MMM-YYYY" e.g. "19-Dec-2025"
            const char* months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", 
                                    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
            char month_str[4] = {0};
            
            if (sscanf(date, "%d-%3s-%d", &day, month_str, &year) == 3) {
                timeinfo.tm_mday = day;
                timeinfo.tm_year = year - 1900;
                
                // Find month
                for (int i = 0; i < 12; i++) {
                    if (strcmp(month_str, months[i]) == 0) {
                        timeinfo.tm_mon = i;
                        break;
                    }
                }
            }
        }
    }
    
    // Parse time if provided (expected format: "HH:MM" e.g. "14:05")
    if (time_str) {
        int hour, min;
        if (sscanf(time_str, "%d:%d", &hour, &min) == 2) {
            timeinfo.tm_hour = hour;
            timeinfo.tm_min = min;
            timeinfo.tm_sec = 0;
        }
    }
    
    // Set DST flag to auto-detect
    timeinfo.tm_isdst = -1;
    
    // Set system time
    time_t new_time = mktime(&timeinfo);
    ESP_LOGI(TAG, "mktime result: %ld, hour=%d, min=%d, day=%d, mon=%d, year=%d", 
             new_time, timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_mday, timeinfo.tm_mon, timeinfo.tm_year);
    struct timeval tv = {
        .tv_sec = new_time,
        .tv_usec = 0
    };
    
    if (settimeofday(&tv, NULL) == 0) {
        ESP_LOGI(TAG, "System time updated: %s %s", date ? date : "", time_str ? time_str : "");
    } else {
        ESP_LOGE(TAG, "Failed to set system time");
    }
}


// --- Media API ---

void elevator_stop_media(void)
{
    if (current_media_type == MEDIA_TYPE_NONE) {
        ESP_LOGI(TAG, "No media currently running");
        return;
    }
    
    ESP_LOGI(TAG, "Stopping current media type: %d", current_media_type);
    if (ui_mediaContainer) {
        lv_obj_add_flag(ui_mediaContainer, LV_OBJ_FLAG_HIDDEN);
    }
    if (ui_mediaContainer2) {
        lv_obj_add_flag(ui_mediaContainer2, LV_OBJ_FLAG_HIDDEN);
    }
    if (ui_mediaContainer3) {
        lv_obj_add_flag(ui_mediaContainer3, LV_OBJ_FLAG_HIDDEN);
    }
    
    if (current_media_type == MEDIA_TYPE_SLIDESHOW) {
        if (slideshow_task_handle) {
            // Signal the task to stop
            stop_slideshow_flag = true;
            
            // Wait for task to finish with timeout
            int timeout_ms = 2000;
            int wait_step = 100;
            for (int i = 0; i < timeout_ms / wait_step; i++) {
                if (slideshow_task_handle == NULL) {
                    break;
                }
                vTaskDelay(pdMS_TO_TICKS(wait_step));
            }
            
            // If still running, forcefully delete
            if (slideshow_task_handle != NULL) {
                ESP_LOGW(TAG, "Slideshow task did not stop gracefully, force deleting");
                vTaskDelete(slideshow_task_handle);
                slideshow_task_handle = NULL;
            }
            
            stop_slideshow_flag = false;
            ESP_LOGI(TAG, "Slideshow stopped");
        }
    }
    else if (current_media_type == MEDIA_TYPE_VIDEO) {
        if (video_task_handle) {
            // Signal the task to stop
            stop_video_flag = true;
            
            // Wait for task to finish with timeout
            int timeout_ms = 2000;
            int wait_step = 100;
            for (int i = 0; i < timeout_ms / wait_step; i++) {
                if (video_task_handle == NULL) {
                    break;
                }
                vTaskDelay(pdMS_TO_TICKS(wait_step));
            }
            
            // If still running, forcefully delete
            if (video_task_handle != NULL) {
                ESP_LOGW(TAG, "Video task did not stop gracefully, force deleting");
                vTaskDelete(video_task_handle);
                video_task_handle = NULL;
            }
            
            stop_video_flag = false;
            ESP_LOGI(TAG, "Video stopped");
        }
    }
    
    current_media_type = MEDIA_TYPE_NONE;
}

void elevator_start_media(media_type_t type)
{
    if (type == MEDIA_TYPE_NONE) {
        ESP_LOGW(TAG, "MEDIA_TYPE_NONE requested, stopping current media");
        elevator_stop_media();
    }
    
    // Stop any currently running media
    if (current_media_type != MEDIA_TYPE_NONE) {
        ESP_LOGI(TAG, "Stopping current media before starting new one");
        elevator_stop_media();
    }
    
    ESP_LOGI(TAG, "Starting media type: %d", type);
    

    if (ui_mediaContainer) {
        lv_obj_remove_flag(ui_mediaContainer, LV_OBJ_FLAG_HIDDEN);
    }
    if (ui_mediaContainer2) {
        lv_obj_remove_flag(ui_mediaContainer2, LV_OBJ_FLAG_HIDDEN);
    }
    if (ui_mediaContainer3) {
        lv_obj_remove_flag(ui_mediaContainer3, LV_OBJ_FLAG_HIDDEN);
    }
    
    if (type == MEDIA_TYPE_SLIDESHOW) {
        stop_slideshow_flag = false;
        xTaskCreatePinnedToCore(slideshow_task, "slideshow_task", 4096, (void*)&stop_slideshow_flag, 4, &slideshow_task_handle, 1);
        current_media_type = MEDIA_TYPE_SLIDESHOW;
        ESP_LOGI(TAG, "Slideshow task created");
    }
    else if (type == MEDIA_TYPE_VIDEO) {
        stop_video_flag = false;
        xTaskCreatePinnedToCore(video_playback_task, "video_task", 8192, (void*)&stop_video_flag, 4, &video_task_handle, 1);
        current_media_type = MEDIA_TYPE_VIDEO;
        ESP_LOGI(TAG, "Video task created");
    }
    else {
        ESP_LOGE(TAG, "Invalid media type: %d", type);
    }
}

void elevator_start_video(void)
{
    elevator_start_media(MEDIA_TYPE_VIDEO);
}

void elevator_start_slideshow(void)
{
    elevator_start_media(MEDIA_TYPE_SLIDESHOW);
}


// --- Lock Icon API ---

void elevator_show_lock(void)
{
    show_lock_icon();
}

void elevator_hide_lock(void)
{
    hide_lock_icon();
}

esp_err_t elevator_set_lock_password(const char* password)
{
    if (!password) {
        return ESP_ERR_INVALID_ARG;
    }
    return save_password(password);
}

void elevator_rotate_screen(screenmode_t mode)
{
    if (mode == SCREEN_HORIZONTAL)
    {
        save_flag("boot_mode", 1);
    }
    else
    {
        save_flag("boot_mode", 0);
    }
}

void temp_maintenance_mode(bool mode)
{
    bsp_display_lock(0);
    if(mode)
    {
        if(ui_tempMaintenContainer)
        {
            lv_obj_remove_flag(ui_tempMaintenContainer, LV_OBJ_FLAG_HIDDEN);
        }
        else if(ui_tempMaintenContainer2)
        {
            lv_obj_remove_flag(ui_tempMaintenContainer2, LV_OBJ_FLAG_HIDDEN);
        }
    }
    else
    {
        if(ui_tempMaintenContainer)
        {
            lv_obj_add_flag(ui_tempMaintenContainer, LV_OBJ_FLAG_HIDDEN);
        }
        else if(ui_tempMaintenContainer2)
        {
            lv_obj_add_flag(ui_tempMaintenContainer2, LV_OBJ_FLAG_HIDDEN);
        }
    }
    bsp_display_unlock();
}