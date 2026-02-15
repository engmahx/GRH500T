#ifndef UART_MANAGER_H
#define UART_MANAGER_H

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

// UART Configuration
#define UART_PORT_NUM      UART_NUM_1
#define UART_TX_PIN        27
#define UART_RX_PIN        26
#define UART_BAUD_RATE     115200
#define UART_BUF_SIZE      1024

// Protocol Constants
#define PROTOCOL_START_BYTE 0xAA

// Command IDs (P4 -> C3)
typedef enum {
    CMD_BUTTON_PRESS = 0x01,
    // Add more commands as needed
} uart_tx_cmd_t;

// Command IDs (C3 -> P4)
typedef enum {
    CMD_UPDATE_FLOOR = 0x10,
    CMD_SET_WEIGHT,
    CMD_SET_PERSON_COUNT,
    CMD_ARROW_UP,
    CMD_ARROW_DOWN,
    CMD_FAN_STATUS,
    CMD_WIFI_STATUS,
    CMD_LOCK_STATUS,
    CMD_MAINTENANCE_MODE,
    CMD_TEMP_MAINTENANCE_MODE,
    CMD_PLAY_VIDEO = 0x1A,
    CMD_PLAY_SLIDESHOW = 0x1B,
    CMD_STOP_MEDIA = 0x1C,
    // Add more commands as needed
} uart_rx_cmd_t;

// Function Prototypes
esp_err_t uart_manager_init(void);
void uart_send_command(uint8_t cmd_id, uint8_t *data, uint8_t len);

// Helper functions for sending specific commands
void uart_send_text(const char *text);  // Send plain text without protocol
void uart_send_button_press(const char *button_label);

#endif // UART_MANAGER_H
