file(GLOB_RECURSE SRC_FILES ./*.c)

idf_component_register(SRCS ${SRC_FILES}

INCLUDE_DIRS "." "touch" "mcal"
REQUIRES fatfs spiffs nvs_flash sd_card custom_lodepng esp_driver_jpeg waveshare__esp32_p4_nano
WHOLE_ARCHIVE)

# This tells menuconfig to parse your Kconfig
idf_build_get_property(idf_target IDF_TARGET)

spiffs_create_partition_image(spiffs ../spiffs FLASH_IN_PROJECT)