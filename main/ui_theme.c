#include "ui_theme.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_log.h"
#include <string.h>

static const char *TAG = "UI_THEME";
static const char *NVS_NAMESPACE = "ui_config";
static const char *NVS_KEY_THEME = "theme";

// Default theme
#define DEFAULT_THEME 1  // 1 = Dark, 0 = Light

// Global theme variable (read from NVS at boot)
uint8_t g_use_dark_theme = DEFAULT_THEME;

/**
 * @brief Initialize theme from NVS
 * 
 * This should be called early in ui_init() before creating screens.
 * It reads the theme preference from NVS and sets g_use_dark_theme.
 */
void ui_theme_init(void)
{
    g_use_dark_theme = ui_theme_get_preference();
    ESP_LOGI(TAG, "Theme initialized: %s", g_use_dark_theme ? "Dark" : "Light");
}


/**
 * @brief Get theme preference from NVS
 * 
 * @return uint8_t Theme value (1 for dark, 0 for light)
 */
uint8_t ui_theme_get_preference(void)
{
    nvs_handle_t nvs_handle;
    esp_err_t err;
    uint8_t theme = DEFAULT_THEME;

    // Open NVS
    err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Failed to open NVS for reading theme: %s. Using default.", esp_err_to_name(err));
        return DEFAULT_THEME;
    }

    // Read theme value
    err = nvs_get_u8(nvs_handle, NVS_KEY_THEME, &theme);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGI(TAG, "Theme not found in NVS, using default (dark theme)");
        theme = DEFAULT_THEME;
    } else if (err != ESP_OK) {
        ESP_LOGW(TAG, "Error reading theme from NVS: %s", esp_err_to_name(err));
        theme = DEFAULT_THEME;
    } else {
        ESP_LOGI(TAG, "Theme loaded from NVS: %s", theme ? "Dark" : "Light");
    }

    nvs_close(nvs_handle);
    return theme;
}

/**
 * @brief Set theme preference in NVS
 * 
 * @param use_dark_theme 1 for dark theme, 0 for light theme
 * @return esp_err_t ESP_OK on success
 */
esp_err_t ui_theme_set_preference(uint8_t use_dark_theme)
{
    nvs_handle_t nvs_handle;
    esp_err_t err;

    // Validate input
    if (use_dark_theme > 1) {
        ESP_LOGE(TAG, "Invalid theme value: %d. Must be 0 or 1.", use_dark_theme);
        return ESP_ERR_INVALID_ARG;
    }

    // Open NVS
    err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to open NVS for writing theme: %s", esp_err_to_name(err));
        return err;
    }

    // Write theme value
    err = nvs_set_u8(nvs_handle, NVS_KEY_THEME, use_dark_theme);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to write theme to NVS: %s", esp_err_to_name(err));
        nvs_close(nvs_handle);
        return err;
    }

    // Commit changes
    err = nvs_commit(nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to commit theme to NVS: %s", esp_err_to_name(err));
        nvs_close(nvs_handle);
        return err;
    }

    nvs_close(nvs_handle);
    ESP_LOGI(TAG, "Theme preference saved to NVS: %s (will take effect on next reboot)", 
             use_dark_theme ? "Dark" : "Light");
    
    return ESP_OK;
}

/**
 * @brief Toggle theme preference in NVS
 * 
 * Reads current theme, toggles it, and saves back to NVS.
 * New theme will be applied on next reboot.
 * 
 * @return esp_err_t ESP_OK on success
 */
esp_err_t ui_theme_toggle_preference(void)
{
    uint8_t current_theme = ui_theme_get_preference();
    uint8_t new_theme = !current_theme;
    
    ESP_LOGI(TAG, "Toggling theme from %s to %s (will take effect on reboot)", 
             current_theme ? "Dark" : "Light",
             new_theme ? "Dark" : "Light");
    
    return ui_theme_set_preference(new_theme);
}
