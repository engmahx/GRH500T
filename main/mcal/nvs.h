#ifndef _NVS_H
#define _NVS_H

#ifdef __cplusplus
extern "C" {
#endif

#include "esp_err.h"

void init_nvs();

esp_err_t save_flag(const char *name, uint8_t value);

esp_err_t get_flag(const char *name, uint8_t *value);

esp_err_t save_password(const char *password);

esp_err_t get_password(char *password, size_t max_len);

#ifdef __cplusplus
} /*extern "C"*/
#endif

#endif