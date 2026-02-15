#include <stdio.h>
#include <string.h>
#include <sys/unistd.h>
#include <sys/stat.h>
#include "esp_err.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "esp_spiffs.h"

static const char *TAG = "SPIFFS";

void spiffs_init(void)
{
    ESP_LOGI(TAG, "Initializing SPIFFS");

    esp_vfs_spiffs_conf_t conf = {
      .base_path = "/spiffs",
      .partition_label = "spiffs",
      .max_files = 5,
      .format_if_mount_failed = true
    };

    ESP_ERROR_CHECK(esp_vfs_spiffs_register(&conf));
}

void copy_file_sd_to_spiffs(const char *src_path, const char *dst_path)
{
    FILE *src = fopen(src_path, "rb");
    if (!src) {
        ESP_LOGE(TAG, "Failed to open SD file: %s", src_path);
        return;
    }

    FILE *dst = fopen(dst_path, "wb");
    if (!dst) {
        ESP_LOGE(TAG, "Failed to open SPIFFS file: %s", dst_path);
        fclose(src);
        return;
    }

    const size_t bufsize = 4096; // or smaller
    uint8_t *buffer = malloc(bufsize);
    if (!buffer) {
        ESP_LOGE(TAG, "malloc failed");
        fclose(src);
        fclose(dst);
        return;
    }

    size_t bytes;
    while ((bytes = fread(buffer, 1, bufsize, src)) > 0) {
        if (fwrite(buffer, 1, bytes, dst) != bytes) {
            ESP_LOGE(TAG, "Write error");
            break;
        }
    }

    free(buffer);
    fclose(src);
    fclose(dst);

    ESP_LOGI(TAG, "Copy finished: %s -> %s", src_path, dst_path);
}

bool file_exists(const char *path)
{
    struct stat st;
    if (stat(path, &st) == 0) {
        // file exists
        return true;
    } else {
        // file does not exist
        return false;
    }
}