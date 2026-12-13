idf_component_register(
    SRCS "ponte.c"
    INCLUDE_DIRS "."
    REQUIRES bt nvs_flash esp_driver_uart esp_driver_gpio
)
