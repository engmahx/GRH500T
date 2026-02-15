#include "elevator_api.h"
#include "esp_log.h"
#include "uart_manager.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "ClientApp";

#define NUM_FLOORS 10
static const char* floor_names[NUM_FLOORS] = {"B2", "B1", "G", "1", "2", "3", "4", "5", "6", "7"};

// State variables
static int current_floor_idx = 0; // Starts at B2 (Index 0)
static bool floor_requests[NUM_FLOORS] = {0};
static elevator_button_handle_t btn_handles[NUM_FLOORS];

// Direction state
typedef enum {
    DIR_STOP = 0,
    DIR_UP,
    DIR_DOWN
} elevator_state_t;

static elevator_state_t current_state = DIR_STOP;

// Helper to request a floor
static void request_floor(int index) {
    if (index < 0 || index >= NUM_FLOORS) return;
    
    // If we are already at this floor and stopped, just open door (simulated by unchecking immediately or ignoring)
    if (current_state == DIR_STOP && current_floor_idx == index) {
        ESP_LOGI(TAG, "Already at floor %s", floor_names[index]);
        return;
    }

    ESP_LOGI(TAG, "Requested floor: %s", floor_names[index]);
    floor_requests[index] = true;
    if (btn_handles[index]) {
        elevator_button_set_checked(btn_handles[index], true);
    }
}

// Button Callbacks (Wrappers)
void on_click_B2(void) { request_floor(0); }
void on_click_B1(void) { request_floor(1); }
void on_click_G(void)  { request_floor(2); }
void on_click_A1(void) { request_floor(3); }
void on_click_A2(void) { request_floor(4); }
void on_click_A3(void) { request_floor(5); }
void on_click_A4(void) { request_floor(6); }
void on_click_A5(void) { request_floor(7); }
void on_click_A6(void) { request_floor(8); }
void on_click_A7(void) { request_floor(9); }

// Main Control Logic (SCAN Algorithm)
void elevator_control_task(void *param) {
    ESP_LOGI(TAG, "Elevator Control Task Started");
    
    // Initial display
    elevator_update_floor_number(floor_names[current_floor_idx]);

    while (1) {
        // 1. Check if we need to stop at current floor
        if (floor_requests[current_floor_idx]) {
            ESP_LOGI(TAG, "Arriving at floor %s", floor_names[current_floor_idx]);
            
            // Stop animations temporarily for "Door Open"
            elevator_set_up_animation(false);
            elevator_set_down_animation(false);

            // Clear request
            floor_requests[current_floor_idx] = false;
            if (btn_handles[current_floor_idx]) {
                elevator_button_set_checked(btn_handles[current_floor_idx], false);
            }

            // Simulated door open/close time
            vTaskDelay(pdMS_TO_TICKS(3000));
        }

        // 2. Decide Direction
        bool req_above = false;
        bool req_below = false;

        for (int i = current_floor_idx + 1; i < NUM_FLOORS; i++) {
            if (floor_requests[i]) {
                req_above = true;
                break;
            }
        }
        for (int i = 0; i < current_floor_idx; i++) {
            if (floor_requests[i]) {
                req_below = true;
                break;
            }
        }

        // Simple State Machine for Direction
        if (current_state == DIR_STOP) {
            if (req_above) current_state = DIR_UP;
            else if (req_below) current_state = DIR_DOWN;
        } 
        else if (current_state == DIR_UP) {
            if (!req_above) {
                if (req_below) current_state = DIR_DOWN;
                else current_state = DIR_STOP;
            }
        } 
        else if (current_state == DIR_DOWN) {
            if (!req_below) {
                if (req_above) current_state = DIR_UP;
                else current_state = DIR_STOP;
            }
        }

        // 3. Actuate and Move
        if (current_state == DIR_STOP) {
            elevator_set_up_animation(false);
            elevator_set_down_animation(false);
            vTaskDelay(pdMS_TO_TICKS(100)); // Idle wait
        } 
        else {
            // Start Animation corresponding to direction
            if (current_state == DIR_UP) {
                elevator_set_up_animation(true);
                elevator_set_down_animation(false);
            } else {
                elevator_set_up_animation(false);
                elevator_set_down_animation(true);
            }

            // Travel Time (User requested 2 seconds per floor)
            vTaskDelay(pdMS_TO_TICKS(2000));

            // Update Floor
            if (current_state == DIR_UP) {
                current_floor_idx++;
                if (current_floor_idx >= NUM_FLOORS) current_floor_idx = NUM_FLOORS - 1;
            } else {
                current_floor_idx--;
                if (current_floor_idx < 0) current_floor_idx = 0;
            }

            // Update Display
            elevator_update_floor_number(floor_names[current_floor_idx]);
        }
    }
}

void app_main(void)
{
    elevator_init();
    
    uart_manager_init();

    btn_handles[0] = elevator_add_floor_button("B2", "Basement 2", on_click_B2);
    btn_handles[1] = elevator_add_floor_button("B1", "Basement 1", on_click_B1);
    btn_handles[2] = elevator_add_floor_button("G", "المدخل", on_click_G);
    btn_handles[3] = elevator_add_floor_button("1", "الأول", on_click_A1); 
    btn_handles[4] = elevator_add_floor_button("2", "الثاني", on_click_A2);
    btn_handles[5] = elevator_add_floor_button("3", "الثالث", on_click_A3);
    btn_handles[6] = elevator_add_floor_button("4", "الرابع", on_click_A4);
    btn_handles[7] = elevator_add_floor_button("5", "الخامس", on_click_A5);
    btn_handles[8] = elevator_add_floor_button("6", "السادس", on_click_A6);

    elevator_show_lock();
    elevator_set_lock_password("0000");
    elevator_button_set_lockable(btn_handles[0], true);
    elevator_button_set_lockable(btn_handles[8], true);

    elevator_button_set_disabled(btn_handles[7], true);

    elevator_set_weight(1600);
    elevator_set_person_count(15);
    elevator_set_wifi_status(false);
    elevator_set_fan(false);
    elevator_set_date_time("2026-01-18", "12:00:00");
    //elevator_start_slideshow();
    xTaskCreate(elevator_control_task, "elevator_ctrl", 4096, NULL, 5, NULL);
    elevator_set_logo_invisible();
    elevator_start_video();
}