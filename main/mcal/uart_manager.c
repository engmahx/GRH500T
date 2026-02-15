#include "uart_manager.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "elevator_api.h"

static const char *TAG = "UART_MANAGER";

// Task handle
static TaskHandle_t uart_rx_task_handle = NULL;

// Helper to calculate checksum
static uint8_t calculate_checksum(uint8_t cmd, uint8_t len, uint8_t *data) {
    uint8_t checksum = cmd + len;
    for (int i = 0; i < len; i++) {
        checksum += data[i];
    }
    return checksum;
}

// Helper to process received commands
static void process_command(uint8_t cmd, uint8_t *data, uint8_t len) {
    ESP_LOGI(TAG, "Processing CMD: 0x%02X, Len: %d", cmd, len);
    
    switch (cmd) {
        case CMD_UPDATE_FLOOR:
            if (len >= 1) {
                char floor_str[3] = {0};
                int to_copy = (len > 2) ? 2 : len;
                memcpy(floor_str, data, to_copy);
                elevator_update_floor_number(floor_str);
            }
            break;
            
        case CMD_SET_WEIGHT:
            if (len >= 4) {
                int weight = 0;
                memcpy(&weight, data, 4);
                elevator_set_weight(weight);
            }
            break;
            
        case CMD_SET_PERSON_COUNT:
            if (len >= 4) {
                int count = 0;
                memcpy(&count, data, 4);
                elevator_set_person_count(count);
            }
            break;
            
        case CMD_ARROW_UP:
            if (len >= 1) {
                elevator_set_up_animation(data[0] ? true : false);
            }
            break;
            
        case CMD_ARROW_DOWN:
            if (len >= 1) {
                elevator_set_down_animation(data[0] ? true : false);
            }
            break;
            
        case CMD_FAN_STATUS:
             if (len >= 1) {
                elevator_set_fan(data[0] ? true : false);
            }
            break;
            
        case CMD_WIFI_STATUS:
             if (len >= 1) {
                elevator_set_wifi_status(data[0] ? true : false);
            }
            break;
            
        case CMD_LOCK_STATUS:
             if (len >= 1) {
                if (data[0]) elevator_show_lock();
                else elevator_hide_lock();
            }
            break;
        
        case CMD_TEMP_MAINTENANCE_MODE:
             if (len >= 1) {
                temp_maintenance_mode(data[0] ? true : false);
            }
            break;

        default:
            ESP_LOGW(TAG, "Unknown command received: 0x%02X", cmd);
            break;
    }
}

// RX Task
static void uart_rx_task(void *arg) {
    uint8_t *data = (uint8_t *) malloc(UART_BUF_SIZE);
    if (!data) {
        ESP_LOGE(TAG, "Failed to allocate UART buffer");
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "UART RX task started");
    
    // State machine variables
    enum { STATE_WAIT_START, STATE_WAIT_CMD, STATE_WAIT_LEN, STATE_WAIT_DATA, STATE_WAIT_CHECKSUM } state = STATE_WAIT_START;
    uint8_t cmd = 0;
    uint8_t payload_len = 0;
    uint8_t payload_idx = 0;
    uint8_t payload_buf[256];

    while (1) {
        int rxBytes = uart_read_bytes(UART_PORT_NUM, data, UART_BUF_SIZE, pdMS_TO_TICKS(50)); // Read with short timeout
        
        if (rxBytes > 0) {
            ESP_LOGI(TAG, "Received %d bytes", rxBytes);
            // Always show hex dump for debugging
            ESP_LOGI(TAG, "Raw hex: ");
            for (int j = 0; j < rxBytes; j++) {
                printf("%02X ", data[j]);
            }
            printf("\n");
            
            for (int i = 0; i < rxBytes; i++) {
                uint8_t byte = data[i];
                
                switch (state) {
                    case STATE_WAIT_START:
                        if (byte == PROTOCOL_START_BYTE) {
                            ESP_LOGI(TAG, "✓ Start byte found: 0x%02X", byte);
                            state = STATE_WAIT_CMD;
                        } else {
                            ESP_LOGW(TAG, "✗ Waiting for start byte 0xAA, got: 0x%02X", byte);
                        }
                        break;
                        
                    case STATE_WAIT_CMD:
                        cmd = byte;
                        ESP_LOGI(TAG, "✓ CMD byte: 0x%02X", cmd);
                        state = STATE_WAIT_LEN;
                        break;
                        
                    case STATE_WAIT_LEN:
                        payload_len = byte;
                        payload_idx = 0;
                        ESP_LOGI(TAG, "✓ LEN byte: %d", payload_len);
                        if (payload_len == 0) {
                            state = STATE_WAIT_CHECKSUM;
                        } else {
                            state = STATE_WAIT_DATA;
                        }
                        break;
                        
                    case STATE_WAIT_DATA:
                        payload_buf[payload_idx++] = byte;
                        ESP_LOGI(TAG, "✓ DATA[%d]: 0x%02X", payload_idx-1, byte);
                        if (payload_idx >= payload_len) {
                            state = STATE_WAIT_CHECKSUM;
                        }
                        break;
                        
                    case STATE_WAIT_CHECKSUM:
                        {
                            uint8_t expected = calculate_checksum(cmd, payload_len, payload_buf);
                            if (byte == expected) {
                                ESP_LOGI(TAG, "✓ Checksum OK: 0x%02X", byte);
                                // Valid packet
                                process_command(cmd, payload_buf, payload_len);
                            } else {
                                ESP_LOGW(TAG, "✗ Checksum FAILED! Expected: 0x%02X, Got: 0x%02X", expected, byte);
                                ESP_LOGW(TAG, "   CMD=0x%02X, LEN=%d", cmd, payload_len);
                            }
                            state = STATE_WAIT_START;
                        }
                        break;
                }
            }
        }
    }
    
    free(data);
    vTaskDelete(NULL);
}


esp_err_t uart_manager_init(void) {
    uart_config_t uart_config = {
        .baud_rate = UART_BAUD_RATE,
        .data_bits = UART_DATA_8_BITS,
        .parity    = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    
    ESP_LOGI(TAG, "Initializing UART%d at %d baud", UART_PORT_NUM, UART_BAUD_RATE);
    ESP_LOGI(TAG, "TX Pin: %d, RX Pin: %d", UART_TX_PIN, UART_RX_PIN);
    
    esp_err_t ret = uart_driver_install(UART_PORT_NUM, UART_BUF_SIZE * 2, 0, 0, NULL, 0);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "UART driver install failed: %s", esp_err_to_name(ret));
        return ret;
    }
    ESP_LOGI(TAG, "UART driver installed successfully");
    
    ret = uart_param_config(UART_PORT_NUM, &uart_config);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "UART param config failed: %s", esp_err_to_name(ret));
        return ret;
    }
    ESP_LOGI(TAG, "UART params configured successfully");
    
    ret = uart_set_pin(UART_PORT_NUM, UART_TX_PIN, UART_RX_PIN, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "UART set pin failed: %s", esp_err_to_name(ret));
        return ret;
    }
    ESP_LOGI(TAG, "UART pins set successfully (TX:%d, RX:%d)", UART_TX_PIN, UART_RX_PIN);

    BaseType_t task_ret = xTaskCreate(uart_rx_task, "uart_rx_task", 4096, NULL, 10, &uart_rx_task_handle);
    if (task_ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create UART RX task");
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "UART RX task created successfully");
    
    // Send a test message to verify TX is working
    const char *test_msg = "UART Init OK\r\n";
    int written = uart_write_bytes(UART_PORT_NUM, test_msg, strlen(test_msg));
    ESP_LOGI(TAG, "Test message sent, bytes written: %d", written);
    
    ESP_LOGI(TAG, "UART Manager initialized successfully");
    return ESP_OK;
}

void uart_send_command(uint8_t cmd_id, uint8_t *data, uint8_t len) {
    uint8_t packet[256 + 5]; // Start + Cmd + Len + Data(256) + Checksum
    uint8_t idx = 0;
    
    packet[idx++] = PROTOCOL_START_BYTE;
    packet[idx++] = cmd_id;
    packet[idx++] = len;
    
    if (len > 0 && data != NULL) {
        memcpy(&packet[idx], data, len);
        idx += len;
    }
    
    packet[idx++] = calculate_checksum(cmd_id, len, data);
    
    int written = uart_write_bytes(UART_PORT_NUM, (const char *)packet, idx);
    ESP_LOGI(TAG, "Sent CMD 0x%02X, len=%d, written=%d bytes", cmd_id, len, written);
    ESP_LOG_BUFFER_HEX_LEVEL(TAG, packet, idx, ESP_LOG_DEBUG);
}

void uart_send_text(const char *text) {
    if (text) {
        size_t len = strlen(text);
        int written = uart_write_bytes(UART_PORT_NUM, text, len);
        ESP_LOGI(TAG, "Sent plain text: '%s' (%d bytes)", text, written);
    }
}

void uart_send_button_press(const char *button_label) {
    if (button_label) {
            size_t len = strlen(button_label);
        // Cap length at 250 to stay well within buffer limits
        if (len > 250) len = 250; 
        
        uart_write_bytes(UART_PORT_NUM, button_label, len);
        //uart_send_command(CMD_BUTTON_PRESS, (uint8_t*)button_label, (uint8_t)len);
        ESP_LOGI(TAG, "Sent Button Press: %s", button_label);
    }
}