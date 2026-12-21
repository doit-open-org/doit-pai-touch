idf_component_register(
    SRCS
        "app_main.cc"
        "app/chat.cc"
        "app/speaker.cc"
        "app/ui.cc"
        "board/audio/jl701_audio_link.cc"
        "board/audio/voice.cc"
        "board/display/display.cc"
        "board/display/esp_lcd_touch_cst826.c"
        "board/display/scanout.cc"
        "board/display/spi_dma.cc"
        "wifi/manager.cc"
        "wifi/portal.cc"
        "wifi/profiles.cc"
    PRIV_INCLUDE_DIRS "."
    PRIV_REQUIRES
        rpc701 esp_event esp_timer nvs_flash esp_netif esp_wifi esp_http_server lwip
        esp_driver_gpio esp_driver_uart esp_driver_i2c esp_driver_spi esp_driver_ledc
        esp_lcd esp_hw_support
)

# Scope DMA recovery to the SPI device bound by the display driver.
target_link_options(${COMPONENT_LIB} INTERFACE
    "LINKER:--wrap=spi_bus_add_device"
    "LINKER:--wrap=spi_device_get_trans_result"
    "LINKER:--wrap=spi_device_queue_trans"
)

# Use the Chinese UI font without linking the optional emoji backend.
idf_component_get_property(font_lib 78__xiaozhi-fonts COMPONENT_LIB)
idf_component_get_property(font_dir 78__xiaozhi-fonts COMPONENT_DIR)
set_property(TARGET ${font_lib} PROPERTY SOURCES "${font_dir}/src/font_puhui_16_4.c")
