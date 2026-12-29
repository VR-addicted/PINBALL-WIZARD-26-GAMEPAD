cmake_minimum_required(VERSION 3.16)

if(NOT DEFINED ENV{ESP_IDF_VERSION})
    set(ENV{ESP_IDF_VERSION} "5.4")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(P4-ST7701s-FB)

# Enforce 200MHz PSRAM to prevent MIPI DSI underrun
if(CONFIG_SPIRAM AND NOT CONFIG_SPIRAM_SPEED_200M)
    message(FATAL_ERROR "FATAL BUILD CONFIG ERROR: CONFIG_SPIRAM_SPEED_200M is NOT enabled (current: ${CONFIG_SPIRAM_SPEED}MHz)! PSRAM would run throttled causing ST7701 MIPI DSI underrun flicker. Ensure ESP-IDF 5.4.4 environment is used.")
endif()

littlefs_create_partition_image(storage data FLASH_IN_PROJECT)

# Standardized Post-Build Firmware Bundle Synchronization -> ./FIRMWARE/
add_custom_target(fw_bundle_postbuild ALL
    COMMAND "${PYTHON}" "${CMAKE_SOURCE_DIR}/update_version.py" --post --build-dir "${CMAKE_BINARY_DIR}" --project-name "${CMAKE_PROJECT_NAME}"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    COMMENT "Synchronizing standardized FIRMWARE/ bundle, platform-info.json & last-changes.txt..."
)
add_dependencies(fw_bundle_postbuild app bootloader partition_table_bin)
if(TARGET littlefs_storage_bin)
    add_dependencies(fw_bundle_postbuild littlefs_storage_bin)
endif()



