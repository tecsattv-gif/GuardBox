// GuardBox - configurações guardadas na memória (NVS)
#include "config.h"

#include "esp_log.h"
#include "nvs.h"

static const char *TAG = "config";

config_t g_cfg = {.limite_kmh = 90, .brilho = 100, .contagem_s = 60, .fuso = 0};

static int limitar(int v, int min, int max) { return v < min ? min : (v > max ? max : v); }

void config_carregar(void)
{
    nvs_handle_t h;
    if (nvs_open("guardbox", NVS_READONLY, &h) == ESP_OK) {
        int32_t v;
        if (nvs_get_i32(h, "limite", &v) == ESP_OK) g_cfg.limite_kmh = v;
        if (nvs_get_i32(h, "brilho", &v) == ESP_OK) g_cfg.brilho = v;
        if (nvs_get_i32(h, "fuso", &v) == ESP_OK) g_cfg.fuso = v;
        if (nvs_get_i32(h, "contagem", &v) == ESP_OK) g_cfg.contagem_s = v;
        nvs_close(h);
    }
    g_cfg.limite_kmh = limitar(g_cfg.limite_kmh, 60, 130);
    g_cfg.brilho = limitar(g_cfg.brilho, 10, 100);
    g_cfg.fuso = limitar(g_cfg.fuso, 0, 3);
    g_cfg.contagem_s = limitar(g_cfg.contagem_s, 10, 300);
    ESP_LOGI(TAG, "limite %d km/h, brilho %d%%, fuso %d", g_cfg.limite_kmh, g_cfg.brilho, g_cfg.fuso);
}

void config_guardar(void)
{
    nvs_handle_t h;
    if (nvs_open("guardbox", NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGE(TAG, "nao consegui abrir a NVS");
        return;
    }
    nvs_set_i32(h, "limite", g_cfg.limite_kmh);
    nvs_set_i32(h, "brilho", g_cfg.brilho);
    nvs_set_i32(h, "fuso", g_cfg.fuso);
    nvs_set_i32(h, "contagem", g_cfg.contagem_s);
    nvs_commit(h);
    nvs_close(h);
    ESP_LOGI(TAG, "guardado: limite %d km/h, brilho %d%%, fuso %d", g_cfg.limite_kmh, g_cfg.brilho, g_cfg.fuso);
}
