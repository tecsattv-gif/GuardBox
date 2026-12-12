// Teste mínimo do GuardBox: sem PSRAM e sem ecrã.
// Pisca a luz de fundo do ecrã (GPIO23) de 1 em 1 segundo e escreve no
// terminal USB. Serve para saber se o chip arranca e se a luz funciona.
#include <stdio.h>
#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define PINO_LUZ 23

void app_main(void)
{
    gpio_config_t c = {
        .pin_bit_mask = 1ULL << PINO_LUZ,
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&c);
    int n = 0;
    while (true) {
        gpio_set_level(PINO_LUZ, n & 1);
        ESP_LOGI("teste", "teste-luz a correr %d s, luz %s", n, (n & 1) ? "acesa" : "apagada");
        n++;
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
