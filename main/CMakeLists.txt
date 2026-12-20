idf_component_register(
    SRCS
        "main.cpp"
        "config/app_config.cpp"
        "config/config_backup.cpp"
        "config/profile_mapper.cpp"
        "btn/btn_handler.cpp"
        "input/physical_pins.cpp"
        "ui/ui_manager.cpp"
        "ui/ui_keyboard.cpp"
        "ui/ui_virtual_keyboard.cpp"
        "ble/ble_manager.cpp"
        "ble/ble_hid_std.cpp"
        "ble/ble_xinput.cpp"
        "bridge/c6_sdio_bridge.cpp"
        "wifi/wifi_manager.cpp"
        "usb/usb_manager.cpp"
        "usb/usb_cdc.cpp"
        "usb/usb_hid_std.cpp"
        "usb/usb_xinput.cpp"
        "audio/audio_manager.cpp"
        "pedal/pedal_manager.cpp"
        "flasher/c6_flasher.cpp"
        "led/led_animations.cpp"
    INCLUDE_DIRS
        "."
        "config"
        "btn"
        "input"
        "ui"
        "ble"
        "bridge"
        "wifi"
        "usb"
        "audio"
        "pedal"
        "flasher"
        "led"
        "../../PBWZ-SHARED-PROTOCOL"
    REQUIRES
        LovyanGFX
        esp_lcd_st7701
        esp_lcd
        esp_mm
        esp_hw_support
        esp_littlefs
        led_strip
        esp_driver_i2c
        esp_driver_i2s
        esp_driver_usb_serial_jtag
        esp_driver_uart
        espressif__esp-serial-flasher
        nvs_flash
        json
        bt
        esp_hid
        esp_wifi
        esp_netif
        lwip
        espressif__esp_hosted
        esp_tinyusb
)

# Compiler-Optimierungen für Echtzeit-Eingabe und Loop-Performance
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -ffast-math)

# Build version bump target executed on EVERY build (Pre-Compile)
add_custom_target(bump_build_version ALL
    COMMAND "${PYTHON}" "${CMAKE_SOURCE_DIR}/update_version.py" --pre
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    COMMENT "Auto-incrementing build version counter..."
)
add_dependencies(${COMPONENT_LIB} bump_build_version)