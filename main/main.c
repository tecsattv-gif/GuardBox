// GuardBox - SpeedGuard + TacoGuard na placa Guition JC4880P443 (ESP32-P4 + C6)
// Versão 0.2.0: tela ligada (ST7701S por MIPI-DSI + toque GT911), tela de abertura
// e painel com a velocidade do GPS (u-blox M10 no conector INPUT).
#include <stdio.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "board_p4.h"
#include "lvgl_glue.h"
#include "gps.h"
#include "ui.h"

static const char *TAG = "guardbox";

#define GUARDBOX_VERSION "0.2.2"

void app_main(void)
{
    // diagnóstico: espera 8 s antes de ligar a tela, para dar tempo de abrir
    // o terminal série no PC depois de a porta USB reaparecer
    for (int i = 8; i > 0; i--) {
        ESP_LOGI(TAG, "GuardBox v%s a arrancar... %d", GUARDBOX_VERSION, i);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    ESP_LOGI(TAG, "GuardBox v%s - Luiz Alberto Cardoso", GUARDBOX_VERSION);

    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    // tela
    if (board_p4_display_init() != ESP_OK) {
        ESP_LOGE(TAG, "Falha ao ligar a tela");
    }
    if (!lvgl_glue_start(true)) {
        ESP_LOGE(TAG, "Falha ao iniciar o LVGL");
    }

    // GPS
    gps_start();

    // telas
    if (lvgl_glue_lock(0)) {
        ui_start(GUARDBOX_VERSION);
        lvgl_glue_unlock();
    }

    // registo no monitor USB (útil para testes)
    while (true) {
        gps_data_t g;
        gps_get(&g);
        if (g.last_update_us == 0) {
            ESP_LOGW(TAG, "Sem dados do GPS - verificar o cabo no conector INPUT");
        } else {
            ESP_LOGI(TAG, "%3.0f km/h | sats %2u | fix %d", g.speed_kmh, g.sats, g.valid);
        }
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}
