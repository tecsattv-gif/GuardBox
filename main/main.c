// GuardBox - SpeedGuard + TacoGuard na placa Guition JC4880P443 (ESP32-P4 + C6)
// Etapa 1: teste do GPS. Mostra velocidade e satelites no monitor serie (USB).
// A tela (LVGL) entra quando tivermos o codigo de inicializacao da Guition.
#include <stdio.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gps.h"

static const char *TAG = "guardbox";

#define GUARDBOX_VERSION "0.1.0"

void app_main(void)
{
    ESP_LOGI(TAG, "GuardBox v%s - Luiz Alberto Cardoso", GUARDBOX_VERSION);
    gps_start();

    while (true) {
        gps_data_t g;
        gps_get(&g);
        int64_t age_ms = (esp_timer_get_time() - g.last_update_us) / 1000;

        if (g.last_update_us == 0) {
            ESP_LOGW(TAG, "Sem dados do GPS - verificar fios TX/RX e alimentacao");
        } else if (!g.valid) {
            ESP_LOGI(TAG, "A procurar satelites... (%u em uso)", g.sats);
        } else {
            ESP_LOGI(TAG, "%3.0f km/h | sats %2u | hdop %.1f | %.6f, %.6f | %02u:%02u:%02u UTC | idade %lld ms",
                     g.speed_kmh, g.sats, g.hdop, g.lat, g.lon,
                     g.hour, g.min, g.sec, age_ms);
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
