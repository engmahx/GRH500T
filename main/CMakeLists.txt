idf_component_register(SRCS "main.c" "gui_font.c" "avi_player.c" "mcal/sdcard.c"
    INCLUDE_DIRS "." "mcal"
    REQUIRES fatfs sd_card esp_driver_jpeg waveshare__esp32_p4_nano esp_timer
    WHOLE_ARCHIVE)