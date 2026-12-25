// GuardBox - configurações guardadas na memória (NVS)
#include "config.h"

#include "esp_log.h"
#include "nvs.h"

static const char *TAG = "config";

config_t g_cfg = {.limite_kmh = 90, .brilho = 100, .contagem_s = 60, .aviso_modo = AVISO_VOZ, .voz = 0, .volume = 80, .comunidade = 1, .fuso = 0, .fuso_auto = 1, .brilho_noite = 30, .noite_auto = 1};

static int limitar(int v, int min, int max) { return v < min ? min : (v > max ? max : v); }

void config_carregar(void)
{
    nvs_handle_t h;
    if (nvs_open("guardbox", NVS_READONLY, &h) == ESP_OK) {
        int32_t v;
        if (nvs_get_i32(h, "limite", &v) == ESP_OK) g_cfg.limite_kmh = v;
        if (nvs_get_i32(h, "brilho", &v) == ESP_OK) g_cfg.brilho = v;
        if (nvs_get_i32(h, "fuso", &v) == ESP_OK) g_cfg.fuso = v;
        // quem vem de uma versão sem o automático: fica ligado, menos com as regras do Brasil
        if (nvs_get_i32(h, "fuso_auto", &v) == ESP_OK) g_cfg.fuso_auto = v;
        else g_cfg.fuso_auto = !fuso_brasil(g_cfg.fuso);
        if (nvs_get_i32(h, "brilho_n", &v) == ESP_OK) g_cfg.brilho_noite = v;
        if (nvs_get_i32(h, "noite", &v) == ESP_OK) g_cfg.noite_auto = v;
        if (nvs_get_i32(h, "contagem", &v) == ESP_OK) g_cfg.contagem_s = v;
        if (nvs_get_i32(h, "aviso", &v) == ESP_OK) g_cfg.aviso_modo = v;
        if (nvs_get_i32(h, "voz", &v) == ESP_OK) g_cfg.voz = v;
        if (nvs_get_i32(h, "volume", &v) == ESP_OK) g_cfg.volume = v;
        if (nvs_get_i32(h, "comunid", &v) == ESP_OK) g_cfg.comunidade = v;
        nvs_close(h);
    }
    g_cfg.limite_kmh = limitar(g_cfg.limite_kmh, 60, 130);
    g_cfg.brilho = limitar(g_cfg.brilho, 10, 100);
    g_cfg.fuso = limitar(g_cfg.fuso, 0, FUSO_MAX);
    g_cfg.fuso_auto = g_cfg.fuso_auto && !fuso_brasil(g_cfg.fuso) ? 1 : 0;
    g_cfg.brilho_noite = limitar(g_cfg.brilho_noite, 5, 100);
    g_cfg.noite_auto = g_cfg.noite_auto ? 1 : 0;
    g_cfg.contagem_s = limitar(g_cfg.contagem_s, 10, 300);
    g_cfg.aviso_modo = limitar(g_cfg.aviso_modo, 0, 2);
    g_cfg.voz = limitar(g_cfg.voz, 0, 1);
    g_cfg.volume = limitar(g_cfg.volume, 0, 100);
    g_cfg.comunidade = g_cfg.comunidade ? 1 : 0;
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
    nvs_set_i32(h, "fuso_auto", g_cfg.fuso_auto);
    nvs_set_i32(h, "brilho_n", g_cfg.brilho_noite);
    nvs_set_i32(h, "noite", g_cfg.noite_auto);
    nvs_set_i32(h, "contagem", g_cfg.contagem_s);
    nvs_set_i32(h, "aviso", g_cfg.aviso_modo);
    nvs_set_i32(h, "voz", g_cfg.voz);
    nvs_set_i32(h, "volume", g_cfg.volume);
    nvs_set_i32(h, "comunid", g_cfg.comunidade);
    nvs_commit(h);
    nvs_close(h);
    ESP_LOGI(TAG, "guardado: limite %d km/h, brilho %d%%, fuso %d", g_cfg.limite_kmh, g_cfg.brilho, g_cfg.fuso);
}

// ---------------------------------------------------------------- hora local
static int dia_semana(int y, int m, int d)   // 0 = domingo
{
    static const int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) y -= 1;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}

static void civil(int64_t dias, int *y, int *m, int *d)   // dias desde 1970-01-01
{
    dias += 719468;
    int64_t era = (dias >= 0 ? dias : dias - 146096) / 146097;
    unsigned doe = (unsigned)(dias - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t yy = (int64_t)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    *y = (int)(yy + (*m <= 2));
}

static bool verao_europeu_utc(int64_t utc)
{
    int y, m, d;
    civil(utc / 86400, &y, &m, &d);
    int h = (int)((utc % 86400) / 3600);
    if (m < 3 || m > 10) return false;
    if (m > 3 && m < 10) return true;
    int ultimo = 31 - dia_semana(y, m, 31);
    bool depois = (d > ultimo) || (d == ultimo && h >= 1);
    return m == 3 ? depois : !depois;
}

int64_t config_hora_local(int64_t utc)
{
    // horário de verão: último domingo de março a último domingo de outubro, às 01:00 UTC, igual em
    // toda a UE, Reino Unido, Suíça, Noruega, Balcãs e Ucrânia; não há no Brasil, Turquia, Bielorrússia,
    // Rússia e Islândia
    static const int desvio[] = {0, 1, 2, -3, 3, 0, 2};
    static const bool tem_verao[] = {true, true, true, false, false, false, false};
    int f = g_cfg.fuso;
    int v = (tem_verao[f] && verao_europeu_utc(utc)) ? 1 : 0;
    return utc + (int64_t)(desvio[f] + v) * 3600;
}
