file(GLOB FONT_SRCS "fonts/*.c" "radio/*.c")
# base de radares e parks da Europa: criada por tools/gerar_base.py (ver build.yml).
# Sem ela o programa compila na mesma, com a base vazia.
if(NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/base.bin")
    file(WRITE "${CMAKE_CURRENT_LIST_DIR}/base.bin" "vazia")
endif()
idf_component_register(
    SRCS "main.c" "gps.c" "ui.c" "config.c" "fuso.c" "wifi.c" "ota.c" "audio.c" "sdcard.c" "taco.c" "radar.c" "base.c" "net.c" "clima.c" "diag.c" "ponte.c" "board_p4.c" "lvgl_glue.c" ${FONT_SRCS}
    INCLUDE_DIRS "."
    LDFRAGMENTS "radio/radio.lf"
    EMBED_FILES "bip.wav" "base.bin" "radio/icone.png"
    EMBED_TXTFILES "radio/controle.html"
    REQUIRES esp_driver_uart esp_driver_gpio esp_driver_i2c esp_driver_ledc esp_driver_ppa esp_driver_i2s esp_driver_sdmmc sdmmc fatfs vfs esp_partition
             esp_lcd esp_timer esp_mm esp_hw_support nvs_flash
             esp_wifi esp_netif esp_event esp_http_client esp_https_ota app_update json mbedtls
             esp_http_server esp-tls lwip esp_audio_codec
)
# avisos de fontes geradas e do código da placa não devem parar a compilação
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-unused-variable -Wno-unused-function -Wno-comment
    -Wno-error=deprecated-declarations -Wno-cast-function-type -Wno-stringop-truncation -Wno-format-truncation -Wno-format-overflow)
# diag.c guarda o motivo das falhas antes de a placa reiniciar
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler")
