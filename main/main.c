// GuardBox - SpeedGuard + TacoGuard na placa Guition JC4880P443 (ESP32-P4 + C6)
// Som, cartão SD, TacoGuard e SpeedGuard (0.5.0); tela ST7701S por MIPI-DSI + toque GT911;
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
#include "wifi.h"
#include "ota.h"
#include "config.h"
#include "sdcard.h"
#include "audio.h"
#include "taco.h"
#include "ponte.h"
#include "diag.h"
#include "radar.h"
#include "radio/comum.h"

static const char *TAG = "guardbox";

#define GUARDBOX_VERSION "0.9.1"

// diagnóstico: escreve no terminal USB, a cada 2 s, o passo em que o arranque
// está. Se a tela travar, a última linha mostra onde.
static void heartbeat_task(void *arg)
{
    while (true) {
        ESP_LOGI(TAG, "vivo %llds | passo: %s",
                 (long long)(esp_timer_get_time() / 1000000), board_p4_boot_step);
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

void app_main(void)
{
    // diagnóstico: luz de fundo acesa logo no arranque (se acender, a placa
    // está a correr o GuardBox e a alimentação da tela está boa)
    board_p4_backlight(true);
    xTaskCreate(heartbeat_task, "heartbeat", 3072, NULL, 10, NULL);

    // espera 3 s antes de ligar a tela, para dar tempo de abrir o terminal
    // série no PC depois de a porta USB reaparecer
    board_p4_boot_step = "espera inicial";
    for (int i = 3; i > 0; i--) {
        ESP_LOGI(TAG, "GuardBox v%s a arrancar... %d", GUARDBOX_VERSION, i);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    ESP_LOGI(TAG, "GuardBox v%s - Luiz Alberto Cardoso", GUARDBOX_VERSION);

    board_p4_boot_step = "nvs";
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    config_carregar();
    diag_iniciar();    // porque reiniciou da última vez

    // tela
    if (board_p4_display_init() != ESP_OK) {
        ESP_LOGE(TAG, "Falha ao ligar a tela");
    }
    board_p4_boot_step = "lvgl";
    if (!lvgl_glue_start(true)) {
        ESP_LOGE(TAG, "Falha ao iniciar o LVGL");
    }

    // som (o codec usa o I2S e o I2C do toque)
    board_p4_boot_step = "som";
    audio_iniciar();

    // GPS e TacoGuard
    board_p4_boot_step = "gps";
    gps_start();
    taco_iniciar();
    radionet_iniciar();   // rádio pela internet; diz também para que serve a ESP32 ligada aos fios
    ponte_iniciar(!radionet_ok() || !radionet_esp_bluetooth());   // ESP32 da ponte antiga (só se for essa que lá está)
    ponte_auto_atualizar("v" GUARDBOX_VERSION);

    // SpeedGuard: radares, avisos e parks (antes das telas, que leem o estado)
    board_p4_boot_step = "radar";
    radar_iniciar();

    // telas
    if (lvgl_glue_lock(0)) {
        board_p4_boot_step = "telas";
        ui_start(GUARDBOX_VERSION);
        lvgl_glue_unlock();
    }

    // Wi-Fi (ESP32-C6) e atualização automática
    board_p4_boot_step = "wifi";
    wifi_iniciar();
    ota_iniciar(GUARDBOX_VERSION);

    // cartão SD: depois do Wi-Fi, que inicia o controlador SDMMC partilhado
    // (o Wi-Fi usa o slot 1, o cartão o slot 0 - como no exemplo da Espressif)
    board_p4_boot_step = "sd";
    for (int i = 0; i < 150 && !wifi_arranque_terminado(); i++) vTaskDelay(pdMS_TO_TICKS(100));
    sdcard_montar();
    ota_marcar_valida();   // chegou até aqui: a versão arranca bem

    board_p4_boot_step = "a funcionar";
    // registo no monitor USB (útil para testes)
    while (true) {
        gps_data_t g;
        gps_get(&g);
        diag_passo(g.last_update_us && g.year > 2000 ? gps_utc(&g) : 0);   // só aqui: antes o GPS ainda não existe
        if (g.last_update_us == 0) {
            ESP_LOGW(TAG, "Sem dados do GPS - verificar o cabo no conector INPUT");
        } else {
            ESP_LOGI(TAG, "%3.0f km/h | sats %2u | fix %d", g.speed_kmh, g.sats, g.valid);
        }
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}
