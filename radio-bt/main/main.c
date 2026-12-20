// GuardBox - web rádio na ESP32-WROOM-32D, por Bluetooth, para o rádio do caminhão.
// As rádios vêm da lista do app WebRádio (Firebase) e trocam-se com ▶| |◀ no rádio do caminhão.
#include "comum.h"
#include <string.h>
#include "driver/gpio.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

#define TAG "principal"
#define BOTAO GPIO_NUM_0   // botão BOOT da placa

cfg_t g_cfg;
volatile int g_sit = SIT_SEM_WIFI;
volatile bool g_wifi, g_tocando;

void cfg_guardar(void)
{
    nvs_handle_t h;
    if (nvs_open("radio", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "cfg", &g_cfg, sizeof g_cfg);
    nvs_commit(h);
    nvs_close(h);
}

void nvs_txt_ler(const char *k, char *o, size_t max)
{
    nvs_handle_t h;
    o[0] = 0;
    if (nvs_open("radio", NVS_READONLY, &h) != ESP_OK) return;
    size_t n = max;
    if (nvs_get_str(h, k, o, &n) != ESP_OK) o[0] = 0;
    nvs_close(h);
}

void nvs_txt_gravar(const char *k, const char *t)
{
    nvs_handle_t h;
    if (nvs_open("radio", NVS_READWRITE, &h) != ESP_OK) return;
    if (t && t[0]) nvs_set_str(h, k, t);
    else nvs_erase_key(h, k);
    nvs_commit(h);
    nvs_close(h);
}

// esquece o aparelho Bluetooth guardado; na próxima vez procura o que tiver este nome
void bt_mudar_aparelho(const char *nome)
{
    g_cfg.tem_bda = false;
    cfg_guardar();
    nvs_txt_gravar("bt_nome", nome);
    nvs_txt_gravar("bt_atual", "");
}

static bool cfg_ler(void)   // devolve true se foi pedida a configuração
{
    nvs_handle_t h;
    uint8_t pedir = 0;
    if (nvs_open("radio", NVS_READWRITE, &h) == ESP_OK) {
        size_t n = sizeof g_cfg;
        if (nvs_get_blob(h, "cfg", &g_cfg, &n) != ESP_OK || n != sizeof g_cfg) memset(&g_cfg, 0, sizeof g_cfg);
        if (nvs_get_u8(h, "pedir", &pedir) == ESP_OK && pedir) { nvs_erase_key(h, "pedir"); nvs_commit(h); }
        nvs_close(h);
    }
    if (!g_cfg.url[0]) strcpy(g_cfg.url, URL_PADRAO);
    return pedir || !g_cfg.ssid[0];
}

static void ev(void *a, esp_event_base_t b, int32_t id, void *d)
{
    if (b == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        if (g_wifi) ESP_LOGW(TAG, "Wi-Fi caiu");
        else ESP_LOGW(TAG, "Wi-Fi \"%s\" não ligou (motivo %d)", g_cfg.ssid, ((wifi_event_sta_disconnected_t *)d)->reason);
        g_wifi = false;
    } else if (b == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ESP_LOGI(TAG, "Wi-Fi ligado a \"%s\"", g_cfg.ssid);
        g_wifi = true;
    }
}

void app_main(void)
{
    esp_err_t e = nvs_flash_init();
    if (e != ESP_OK) { nvs_flash_erase(); nvs_flash_init(); }
    bool config = cfg_ler();
    ESP_LOGI(TAG, "versão 0.2.7, motivo do arranque %d, modo %s", esp_reset_reason(), config ? "configuração" : "rádio");
    gpio_config_t g = {.pin_bit_mask = 1ULL << BOTAO, .mode = GPIO_MODE_INPUT, .pull_up_en = 1};
    gpio_config(&g);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    if (config) esp_netif_create_default_wifi_ap();
    wifi_init_config_t w = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&w));
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (config) {
        config_web_iniciar();
    } else {
        esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, ev, NULL);
        esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, ev, NULL);
        wifi_config_t c = {0};
        memcpy(c.sta.ssid, g_cfg.ssid, strlen(g_cfg.ssid));
        memcpy(c.sta.password, g_cfg.senha, strnlen(g_cfg.senha, 64));
        c.sta.threshold.authmode = g_cfg.senha[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
        c.sta.pmf_cfg.capable = true;
        esp_wifi_set_mode(WIFI_MODE_STA);
        esp_wifi_set_config(WIFI_IF_STA, &c);
        ESP_ERROR_CHECK(esp_wifi_start());
        esp_wifi_set_ps(WIFI_PS_MIN_MODEM);   // obrigatório com o Bluetooth ligado
        // lista do app: baixa ao ligar a placa (ou quando pedido), antes do Bluetooth
        nvs_handle_t h;
        uint8_t baixar = 0;
        if (nvs_open("radio", NVS_READWRITE, &h) == ESP_OK) {
            if (nvs_get_u8(h, "baixar", &baixar) == ESP_OK) { nvs_erase_key(h, "baixar"); nvs_commit(h); }
            nvs_close(h);
        }
        char cod[24];
        lista_codigo(cod, sizeof cod);
        if (cod[0] && (baixar || esp_reset_reason() != ESP_RST_SW || !lista_total())) {
            ESP_LOGI(TAG, "à espera do Wi-Fi para baixar a lista do app (até 20 s)...");
            for (int i = 0; i < 200 && !g_wifi; i++) {
                if (i % 50 == 0) esp_wifi_connect();
                vTaskDelay(pdMS_TO_TICKS(100));
            }
            int n = g_wifi ? lista_baixar() : -1;
            if (n > 0) ESP_LOGI(TAG, "lista do app: %d rádios", n);
            else ESP_LOGW(TAG, "sem lista nova: fica a guardada (%d rádios)", lista_total());
        }
    }
    // na configuração o Bluetooth fica desligado: partilha a antena com o Wi-Fi e atrapalhava a página
    if (!config) { bt_iniciar(); radio_iniciar(); }

    serie_iniciar(config);

    int seg = 0, premido = 0, tent = 9, dec = 0;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(100));
        // botão BOOT: toque curto = próxima rádio; 3 s = abrir a configuração
        if (!gpio_get_level(BOTAO)) premido++;
        else {
            if (premido >= 1 && premido < 10 && !config) radio_mudar(1);
            premido = 0;
        }
        if (++dec < 10) continue;
        dec = 0;
        if (premido >= 30) {
            nvs_handle_t h;
            if (nvs_open("radio", NVS_READWRITE, &h) == ESP_OK) { nvs_set_u8(h, "pedir", 1); nvs_commit(h); nvs_close(h); }
            esp_restart();
        }
        if (config) continue;
        if (g_wifi) tent = 0;
        else if (++tent >= 10) { tent = 0; esp_wifi_connect(); }
        if (++seg % 5 == 0) {
            char t[240];
            radio_estado(t, sizeof t);
            ESP_LOGI(TAG, "Wi-Fi %s | rádio do caminhão %s%s | %s | memória %u (mín. %u)", g_wifi ? "ok" : "NÃO",
                     bt_ligado() ? "ligado" : "NÃO", g_tocando ? ", som a sair" : "", t,
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT));
        }
    }
}
