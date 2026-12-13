// GuardBox - Wi-Fi pelo ESP32-C6 (ESP-Hosted por SDIO, como o firmware de fábrica da Guition)
#include "wifi.h"

#include <string.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include <stdlib.h>
#include "esp_wifi.h"
#include "esp_hosted.h"
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "ponte.h"

static const char *TAG = "wifi";

static volatile wifi_estado_t s_estado = WIFI_DESLIGADO;
static volatile bool s_a_procurar = false;
static bool s_pronto = false;
static char s_ssid[33] = "";
static char s_pass[65] = "";
static wifi_rede_t s_redes[WIFI_MAX_REDES];
static int s_n_redes = 0;
static esp_timer_handle_t s_retry = NULL;
static char s_fw[32] = "C6: ?";
static char s_diag[160] = "A iniciar o chip Wi-Fi…";
static int s_tentativa = 0;   // 0 = procura com a configuração do C6, 1 = ativa e explícita, 2 = passiva

static esp_err_t iniciar_procura(void)
{
    if (s_tentativa == 0) {
        // sem estrutura: o C6 usa a configuração dele (evita diferenças de versão host/C6)
        return esp_wifi_scan_start(NULL, false);
    }
    wifi_scan_config_t sc = {0};
    sc.show_hidden = true;
    sc.channel = 0;                                   // todos os canais
    if (s_tentativa == 1) {
        sc.scan_type = WIFI_SCAN_TYPE_ACTIVE;
        sc.scan_time.active.min = 120;
        sc.scan_time.active.max = 300;
    } else {
        sc.scan_type = WIFI_SCAN_TYPE_PASSIVE;
        sc.scan_time.passive = 360;
    }
    return esp_wifi_scan_start(&sc, false);
}

static void diag(const char *txt)
{
    snprintf(s_diag, sizeof s_diag, "%s  |  %s", s_fw, txt);
    ESP_LOGI(TAG, "%s", s_diag);
}

static void guardar_nvs(void)
{
    nvs_handle_t h;
    if (nvs_open("wifi", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_str(h, "ssid", s_ssid);
    nvs_set_str(h, "pass", s_pass);
    nvs_commit(h);
    nvs_close(h);
}

static void ler_nvs(void)
{
    nvs_handle_t h;
    if (nvs_open("wifi", NVS_READONLY, &h) != ESP_OK) return;
    size_t n = sizeof s_ssid;
    if (nvs_get_str(h, "ssid", s_ssid, &n) != ESP_OK) s_ssid[0] = 0;
    n = sizeof s_pass;
    if (nvs_get_str(h, "pass", s_pass, &n) != ESP_OK) s_pass[0] = 0;
    nvs_close(h);
}

static void aplicar_e_ligar(void)
{
    if (!s_pronto || s_ssid[0] == 0) return;
    wifi_config_t c = {0};
    strncpy((char *)c.sta.ssid, s_ssid, sizeof c.sta.ssid);
    strncpy((char *)c.sta.password, s_pass, sizeof c.sta.password);
    c.sta.threshold.authmode = s_pass[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
    c.sta.pmf_cfg.capable = true;
    esp_wifi_disconnect();
    esp_wifi_set_config(WIFI_IF_STA, &c);
    s_estado = WIFI_A_LIGAR;
    ESP_LOGI(TAG, "a ligar a \"%s\"", s_ssid);
    esp_wifi_connect();
}

static void retry_cb(void *arg)
{
    (void)arg;
    if (s_estado != WIFI_LIGADO && !s_a_procurar) aplicar_e_ligar();
}

static void eventos(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *d = data;
        ESP_LOGW(TAG, "desligado (motivo %d)", d->reason);
        if (s_ssid[0]) {
            s_estado = WIFI_FALHOU;
            esp_timer_stop(s_retry);
            esp_timer_start_once(s_retry, 15 * 1000000ULL);   // tenta de novo em 15 s
        } else {
            s_estado = WIFI_DESLIGADO;
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        uint16_t n = WIFI_MAX_REDES;
        wifi_ap_record_t *ap = calloc(WIFI_MAX_REDES, sizeof(wifi_ap_record_t));
        int k = 0;
        if (ap && esp_wifi_scan_get_ap_records(&n, ap) == ESP_OK) {
            for (int i = 0; i < n && k < WIFI_MAX_REDES; i++) {
                if (ap[i].ssid[0] == 0) continue;
                bool repetida = false;
                for (int j = 0; j < k; j++)
                    if (strcmp(s_redes[j].ssid, (char *)ap[i].ssid) == 0) repetida = true;
                if (repetida) continue;
                strncpy(s_redes[k].ssid, (char *)ap[i].ssid, 32);
                s_redes[k].ssid[32] = 0;
                s_redes[k].rssi = ap[i].rssi;
                s_redes[k].protegida = ap[i].authmode != WIFI_AUTH_OPEN;
                k++;
            }
        }
        free(ap);
        s_n_redes = k;
        wifi_event_sta_scan_done_t *sd = data;
        uint16_t num = 0;
        esp_wifi_scan_get_ap_num(&num);
        if (k == 0 && s_tentativa < 2) {
            // nada visto: tenta outra vez de outra forma (ativa explícita, depois passiva)
            s_tentativa++;
            char t[96];
            snprintf(t, sizeof t, "0 redes (estado %u, num %u) - nova procura %d/2…",
                     (unsigned)sd->status, (unsigned)num, s_tentativa);
            diag(t);
            if (iniciar_procura() == ESP_OK) return;
        }
        {
            char t[128];
            if (k == 0)
                snprintf(t, sizeof t, "0 redes em 3 procuras. O C6 so ve 2,4 GHz: ponha o hotspot em 2,4 GHz");
            else
                snprintf(t, sizeof t, "procura %d: %d redes (estado %u)", s_tentativa + 1, k, (unsigned)sd->status);
            diag(t);
        }
        s_a_procurar = false;
        ESP_LOGI(TAG, "procura terminada: %d redes", k);
        if (s_estado != WIFI_LIGADO && s_ssid[0]) aplicar_e_ligar();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = data;
        ESP_LOGI(TAG, "ligado a \"%s\", IP " IPSTR, s_ssid, IP2STR(&e->ip_info.ip));
        s_estado = WIFI_LIGADO;
    }
}

static void iniciar_task(void *arg)
{
    (void)arg;
    ESP_ERROR_CHECK(esp_netif_init());
    esp_err_t e = esp_event_loop_create_default();
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) ESP_ERROR_CHECK(e);
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    e = esp_wifi_init(&cfg);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "o chip Wi-Fi (ESP32-C6) nao respondeu: %s", esp_err_to_name(e));
        char t[64];
        snprintf(t, sizeof t, "esp_wifi_init: %s", esp_err_to_name(e));
        diag(t);
        s_estado = WIFI_ERRO_CHIP;
        vTaskDelete(NULL);
        return;
    }
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, eventos, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, eventos, NULL);
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_set_country_code("PT", true);   // canais 1-13 da Europa
    e = esp_wifi_start();
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_start falhou: %s", esp_err_to_name(e));
        char t[64];
        snprintf(t, sizeof t, "esp_wifi_start: %s", esp_err_to_name(e));
        diag(t);
        s_estado = WIFI_ERRO_CHIP;
        vTaskDelete(NULL);
        return;
    }
    s_pronto = true;
    esp_hosted_coprocessor_fwver_t v = {0};
    if (esp_hosted_get_coprocessor_fwversion(&v) == ESP_OK)
        snprintf(s_fw, sizeof s_fw, "C6 v%u.%u.%u", (unsigned)v.major1, (unsigned)v.minor1, (unsigned)v.patch1);
    else
        snprintf(s_fw, sizeof s_fw, "C6 versao ?");
    diag("pronto");
    if (s_ssid[0]) aplicar_e_ligar();
    vTaskDelete(NULL);
}

void wifi_iniciar(void)
{
    ler_nvs();
    if (s_ssid[0]) ponte_wifi_config(s_ssid, s_pass, false);   // a ponte usa a mesma rede
    const esp_timer_create_args_t t = {.callback = retry_cb, .name = "wifi_retry"};
    esp_timer_create(&t, &s_retry);
    // o arranque do C6 pode demorar uns segundos: faz-se numa tarefa à parte
    xTaskCreate(iniciar_task, "wifi_init", 6144, NULL, 5, NULL);
}

bool wifi_procurar(void)
{
    bool ponte = ponte_wifi_procurar();     // a ponte procura também (o C6 não apanha redes)
    if (!s_pronto || s_a_procurar) return ponte;
    if (s_estado == WIFI_A_LIGAR || s_estado == WIFI_FALHOU) esp_wifi_disconnect();
    esp_timer_stop(s_retry);
    s_tentativa = 0;
    esp_err_t e = iniciar_procura();
    if (e != ESP_OK) {
        char t[64];
        snprintf(t, sizeof t, "procura falhou: %s", esp_err_to_name(e));
        diag(t);
        return ponte;
    }
    diag("a procurar…");
    s_a_procurar = true;
    return true;
}

bool wifi_a_procurar(void) { return s_a_procurar || ponte_wifi_a_procurar(); }

int wifi_resultados(wifi_rede_t *out, int max)
{
    int n = s_n_redes < max ? s_n_redes : max;
    memcpy(out, s_redes, n * sizeof(wifi_rede_t));
    // junta as redes que a ponte vê (sem repetir)
    ponte_rede_t pr[WIFI_MAX_REDES];
    int k = ponte_wifi_resultados(pr, WIFI_MAX_REDES);
    for (int i = 0; i < k && n < max; i++) {
        bool rep = false;
        for (int j = 0; j < n; j++) if (!strcmp(out[j].ssid, pr[i].ssid)) rep = true;
        if (rep) continue;
        snprintf(out[n].ssid, sizeof out[n].ssid, "%s", pr[i].ssid);
        out[n].rssi = pr[i].rssi;
        out[n].protegida = pr[i].protegida;
        n++;
    }
    return n;
}

void wifi_ligar(const char *ssid, const char *pass)
{
    strncpy(s_ssid, ssid, sizeof s_ssid - 1);
    s_ssid[sizeof s_ssid - 1] = 0;
    strncpy(s_pass, pass ? pass : "", sizeof s_pass - 1);
    s_pass[sizeof s_pass - 1] = 0;
    guardar_nvs();
    ponte_wifi_config(s_ssid, s_pass, true);
    aplicar_e_ligar();
}

void wifi_esquecer(void)
{
    s_ssid[0] = 0;
    s_pass[0] = 0;
    guardar_nvs();
    ponte_wifi_config("", "", true);
    if (s_pronto) esp_wifi_disconnect();
    s_estado = WIFI_DESLIGADO;
}

// o melhor dos dois: Wi-Fi próprio (C6) ou Wi-Fi da ponte
static int nivel(wifi_estado_t e)
{
    switch (e) {
    case WIFI_LIGADO: return 4;
    case WIFI_A_LIGAR: return 3;
    case WIFI_FALHOU: return 2;
    case WIFI_DESLIGADO: return 1;
    default: return 0;
    }
}

static wifi_estado_t estado_ponte(void)
{
    ponte_info_t i;
    ponte_info(&i);
    if (!i.presente || !i.wifi[0]) return WIFI_ERRO_CHIP;
    if (!strcmp(i.wifi, "LIGADO")) return WIFI_LIGADO;
    if (!strcmp(i.wifi, "LIGANDO")) return WIFI_A_LIGAR;
    if (!strcmp(i.wifi, "FALHOU")) return WIFI_FALHOU;
    return WIFI_DESLIGADO;
}

wifi_estado_t wifi_estado(void)
{
    wifi_estado_t p = estado_ponte();
    return nivel(p) > nivel(s_estado) ? p : s_estado;
}

bool wifi_proprio_ligado(void) { return s_estado == WIFI_LIGADO; }
const char *wifi_ssid(void) { return s_ssid; }

int8_t wifi_rssi(void)
{
    wifi_ap_record_t ap;
    if (s_estado == WIFI_LIGADO && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) return ap.rssi;
    if (ponte_wifi_ligado()) return ponte_wifi_rssi();
    return 0;
}

const char *wifi_diag(void)
{
    static char t[240];
    ponte_info_t i;
    ponte_info(&i);
    const char *pw = !i.presente ? "sem resposta" :
                     !strcmp(i.wifi, "LIGADO") ? "ligada" :
                     !strcmp(i.wifi, "LIGANDO") ? "a ligar" :
                     !strcmp(i.wifi, "FALHOU") ? "não liga (senha ou rede?)" : "sem rede";
    snprintf(t, sizeof t, "%s  |  Wi-Fi da ponte: %s", s_diag, pw);
    return t;
}

// o arranque do chip Wi-Fi terminou (bem ou mal)
bool wifi_arranque_terminado(void) { return s_pronto || s_estado == WIFI_ERRO_CHIP; }
