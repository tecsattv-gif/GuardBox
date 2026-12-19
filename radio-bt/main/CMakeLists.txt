idf_component_register(
    SRCS "main.c" "bt.c" "radio.c" "config_web.c" "serie.c" "util.c" "lista.c"
    INCLUDE_DIRS "."
    REQUIRES bt nvs_flash esp_wifi esp_netif esp_event esp_http_server esp_timer esp_driver_gpio esp_driver_uart lwip esp_http_client mbedtls
    PRIV_REQUIRES esp_audio_codec
)
