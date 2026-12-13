file(GLOB FONT_SRCS "fonts/*.c")
idf_component_register(
    SRCS "main.c" "gps.c" "ui.c" "config.c" "wifi.c" "ota.c" "board_p4.c" "lvgl_glue.c" ${FONT_SRCS}
    INCLUDE_DIRS "."
    REQUIRES esp_driver_uart esp_driver_gpio esp_driver_i2c esp_driver_ledc esp_driver_ppa
             esp_lcd esp_timer esp_mm esp_hw_support nvs_flash
             esp_wifi esp_netif esp_event esp_http_client esp_https_ota app_update json mbedtls
)
# avisos de fontes geradas e do código da placa não devem parar a compilação
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-unused-variable -Wno-unused-function -Wno-comment
    -Wno-error=deprecated-declarations -Wno-cast-function-type -Wno-stringop-truncation)
