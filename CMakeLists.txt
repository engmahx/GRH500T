cmake_minimum_required(VERSION 3.16)

# Disable LVGL in BSP — use raw display/touch drivers for maximum speed
add_compile_definitions(BSP_CONFIG_NO_GRAPHIC_LIB=1)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# "Trim" the build. Include the minimal set of components, main, and anything it depends on.
idf_build_set_property(MINIMAL_BUILD ON)
project(mipi_dsi_panel)
