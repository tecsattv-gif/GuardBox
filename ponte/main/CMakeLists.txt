idf_component_register(
    SRCS "ponte.c" "rede.c"
    INCLUDE_DIRS "."
    REQUIRES bt nvs_flash esp_driver_uart esp_driver_gpio esp_wifi esp_netif esp_event
             esp_http_client esp_https_ota app_update esp_app_format mbedtls esp_timer esp_rom
)
