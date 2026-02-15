#include "nvs_flash.h"
#include "nvs.h"
#include <string.h>

void init_nvs()
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
}

esp_err_t save_flag(const char *name, uint8_t value)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open("storage", NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;

    err = nvs_set_u8(handle, name, value);
    if (err == ESP_OK) err = nvs_commit(handle);

    nvs_close(handle);
    return err;
}

esp_err_t get_flag(const char *name, uint8_t *value)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open("storage", NVS_READONLY, &handle);
    if (err != ESP_OK) return err;

    err = nvs_get_u8(handle, name, value);

    nvs_close(handle);
    return err;  // returns ESP_ERR_NVS_NOT_FOUND if key doesn't exist
}

esp_err_t save_password(const char *password)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open("storage", NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;

    err = nvs_set_str(handle, "lock_pwd", password);
    if (err == ESP_OK) err = nvs_commit(handle);

    nvs_close(handle);
    return err;
}

esp_err_t get_password(char *password, size_t max_len)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open("storage", NVS_READONLY, &handle);
    if (err != ESP_OK) return err;

    size_t required_size = max_len;
    err = nvs_get_str(handle, "lock_pwd", password, &required_size);
    
    nvs_close(handle);
    
    // If password not found, set default password "1234"
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        strncpy(password, "1234", max_len);
        password[max_len - 1] = '\0';
        return ESP_OK;
    }
    
    return err;
}