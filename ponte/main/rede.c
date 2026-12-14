// GuardBox ponte - Wi-Fi e internet para a placa grande.
//
// O Wi-Fi do ESP32-C6 da placa grande não apanha redes, por isso a ponte
// (ESP32-WROOM-32D, com antena na própria placa) liga-se ao hotspot do
// celular e faz os pedidos HTTPS pela placa. Também se atualiza sozinha.
//
// Protocolo (linhas de texto; textos livres em base64, dados com CRC32):
//   placa -> ponte
//     $GB,WIFI,<b64 ssid>,<b64 senha>     guardar a rede e ligar ("" , "" = esquecer)
//     $GB,WPROC                            procurar redes
//     $GB,REQ,<id>,<método>,<b64 url>,<n bytes do corpo>
//     $GB,RQB,<id>,<b64 pedaço do corpo>
//     $GB,RQE,<id>                         fim do pedido: executar
//     $GB,OTA,<tag>                        atualizar a ponte com a versão <tag>
//   ponte -> placa
//     $GB,WEST,<estado>,<rssi>,<b64 ssid>  estado: SEMREDE LIGANDO LIGADO FALHOU
//     $GB,WREDE,<rssi>,<0|1 protegida>,<b64 ssid>   (uma por rede)
//     $GB,WFIM,<n>                         fim da procura
//     $GB,RSL,<id>,<tamanho total ou -1>
//     $GB,RSD,<id>,<crc32 hex>,<b64 dados>
//     $GB,RSE,<id>,<código HTTP ou -1>,<total de bytes>
//     $GB,OEST,<estado>,<0..100>           atualização da ponte: BAIXA OK ERRO IGUAL

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_ota_ops.h"
#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_rom_crc.h"
#include "mbedtls/base64.h"
#include "nvs.h"
#include "comum.h"

#define TAG "rede"
#define URL_OTA "https://github.com/tecsattv-gif/GuardBox/releases/download/%s/guardbox-ponte.bin"

typedef enum { W_SEMREDE, W_LIGANDO, W_LIGADO, W_FALHOU } west_t;
static const char *WEST_TXT[] = {"SEMREDE", "LIGANDO", "LIGADO", "FALHOU"};

static volatile west_t s_w = W_SEMREDE;
static char s_ssid[33] = "";
static char s_pass[65] = "";
static bool s_wifi_pronto = false;
static volatile bool s_procurando = false;
static esp_timer_handle_t s_retry;

// ------------------------------------------------------------------ base64

static bool b64_dec(const char *in, uint8_t *out, size_t max, size_t *n)
{
    size_t k = 0;
    if (mbedtls_base64_decode(out, max, &k, (const unsigned char *)in, strlen(in)) != 0) return false;
    *n = k;
    return true;
}

static void b64_txt(const char *in, char *out, size_t max)
{
    size_t k = 0;
    if (mbedtls_base64_encode((unsigned char *)out, max, &k, (const unsigned char *)in, strlen(in)) != 0) k = 0;
    out[k] = 0;
}

// ------------------------------------------------------------------ Wi-Fi

static void wifi_guardar(void)
{
    nvs_handle_t h;
    if (nvs_open("rede", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_str(h, "ssid", s_ssid);
    nvs_set_str(h, "pass", s_pass);
    nvs_commit(h);
    nvs_close(h);
}

static void wifi_ler(void)
{
    nvs_handle_t h;
    if (nvs_open("rede", NVS_READONLY, &h) != ESP_OK) return;
    size_t n = sizeof s_ssid;
    if (nvs_get_str(h, "ssid", s_ssid, &n) != ESP_OK) s_ssid[0] = 0;
    n = sizeof s_pass;
    if (nvs_get_str(h, "pass", s_pass, &n) != ESP_OK) s_pass[0] = 0;
    nvs_close(h);
}

static void wifi_ligar(void)
{
    if (!s_wifi_pronto) return;
    esp_wifi_disconnect();
    if (!s_ssid[0]) { s_w = W_SEMREDE; return; }
    wifi_config_t c = {0};
    strncpy((char *)c.sta.ssid, s_ssid, sizeof c.sta.ssid);
    strncpy((char *)c.sta.password, s_pass, sizeof c.sta.password);
    c.sta.threshold.authmode = s_pass[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
    c.sta.pmf_cfg.capable = true;
    esp_wifi_set_config(WIFI_IF_STA, &c);
    s_w = W_LIGANDO;
    esp_wifi_connect();
}

static void retry_cb(void *a) { (void)a; if (s_w != W_LIGADO && !s_procurando) wifi_ligar(); }

static void eventos(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_w = s_ssid[0] ? W_FALHOU : W_SEMREDE;
        if (s_ssid[0]) {
            esp_timer_stop(s_retry);
            esp_timer_start_once(s_retry, 10 * 1000000ULL);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        s_w = W_LIGADO;
        ESP_LOGI(TAG, "ligado a %s", s_ssid);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        uint16_t n = 20;
        wifi_ap_record_t *ap = calloc(n, sizeof *ap);
        int k = 0;
        if (ap && esp_wifi_scan_get_ap_records(&n, ap) == ESP_OK) {
            for (int i = 0; i < n; i++) {
                if (!ap[i].ssid[0]) continue;
                char b[64];
                b64_txt((char *)ap[i].ssid, b, sizeof b);
                placa_linha("$GB,WREDE,%d,%d,%s", ap[i].rssi, ap[i].authmode != WIFI_AUTH_OPEN, b);
                k++;
            }
        }
        free(ap);
        placa_linha("$GB,WFIM,%d", k);
        s_procurando = false;
        if (s_w != W_LIGADO && s_ssid[0]) wifi_ligar();
    }
}

static void wifi_procurar(void)
{
    if (!s_wifi_pronto || s_procurando) return;
    if (s_w != W_LIGADO) esp_wifi_disconnect();
    esp_timer_stop(s_retry);
    s_procurando = true;
    if (esp_wifi_scan_start(NULL, false) != ESP_OK) {
        s_procurando = false;
        placa_linha("$GB,WFIM,0");
    }
}

// ------------------------------------------------------------------ pedidos HTTP pela placa

typedef struct {
    int id;
    char metodo[8];
    char *url;
    char *corpo;
    size_t n_corpo, cap_corpo;
} pedido_t;

static pedido_t *s_montar = NULL;          // pedido a chegar da placa
// 0.3.0: uma ligação segura (TLS) de cada vez. Sem PSRAM não há memória para
// duas: a atualização da ponte falhava quando a placa fazia pedidos ao mesmo tempo.
static SemaphoreHandle_t s_tls;
static QueueHandle_t s_fila;

typedef struct {
    int id;
    int total;
    bool rsl;
} envio_t;

static void enviar_dados(envio_t *e, const uint8_t *d, size_t n)
{
    while (n > 0) {
        size_t k = n > 384 ? 384 : n;
        char linha[600];
        int p = snprintf(linha, sizeof linha, "$GB,RSD,%d,%08lx,", e->id,
                         (unsigned long)esp_rom_crc32_le(0, d, k));
        size_t o = 0;
        mbedtls_base64_encode((unsigned char *)linha + p, sizeof linha - p, &o, d, k);
        placa_escrever(linha, p + o);
        e->total += k;
        d += k;
        n -= k;
    }
}

static esp_err_t http_evento(esp_http_client_event_t *ev)
{
    envio_t *e = ev->user_data;
    if (ev->event_id == HTTP_EVENT_ON_DATA && ev->data_len > 0) {
        int st = esp_http_client_get_status_code(ev->client);
        if (st >= 300 && st < 400) return ESP_OK;     // corpo de um redirecionamento: ignorar
        if (!e->rsl) {
            e->rsl = true;
            placa_linha("$GB,RSL,%d,%lld", e->id, (long long)esp_http_client_get_content_length(ev->client));
        }
        enviar_dados(e, ev->data, ev->data_len);
    }
    return ESP_OK;
}

static void executar(pedido_t *p)
{
    envio_t e = {.id = p->id};
    int st = -1;
    // durante a atualização da ponte os pedidos da placa esperam (até 20 s) ou falham
    bool tls = xSemaphoreTake(s_tls, pdMS_TO_TICKS(20000)) == pdTRUE;
    if (tls && s_w == W_LIGADO) {
        esp_http_client_config_t cfg = {
            .url = p->url,
            .crt_bundle_attach = esp_crt_bundle_attach,
            .timeout_ms = 20000,
            .buffer_size = 4096,
            .buffer_size_tx = 2048,
            .max_redirection_count = 5,
            .event_handler = http_evento,
            .user_data = &e,
        };
        esp_http_client_handle_t c = esp_http_client_init(&cfg);
        if (c) {
            esp_http_client_method_t m = HTTP_METHOD_GET;
            if (!strcmp(p->metodo, "POST")) m = HTTP_METHOD_POST;
            else if (!strcmp(p->metodo, "PATCH")) m = HTTP_METHOD_PATCH;
            else if (!strcmp(p->metodo, "DELETE")) m = HTTP_METHOD_DELETE;
            esp_http_client_set_method(c, m);
            esp_http_client_set_header(c, "User-Agent", "GuardBox");
            if (p->n_corpo) {
                esp_http_client_set_header(c, "Content-Type", "application/json");
                esp_http_client_set_post_field(c, p->corpo, p->n_corpo);
            }
            if (esp_http_client_perform(c) == ESP_OK) st = esp_http_client_get_status_code(c);
            esp_http_client_cleanup(c);
        }
    }
    if (tls) xSemaphoreGive(s_tls);
    placa_linha("$GB,RSE,%d,%d,%d", p->id, st, e.total);
}

static void libertar(pedido_t *p)
{
    if (!p) return;
    free(p->url);
    free(p->corpo);
    free(p);
}

static void tarefa_http(void *a)
{
    (void)a;
    pedido_t *p;
    while (true) {
        if (xQueueReceive(s_fila, &p, portMAX_DELAY) == pdTRUE) {
            executar(p);
            libertar(p);
        }
    }
}

// ------------------------------------------------------------------ atualização da própria ponte

static char s_ota_tag[32];
static volatile bool s_ota_a_correr = false;

static esp_err_t ota_uma_vez(const char *url, bool *igual)
{
    esp_http_client_config_t http = {
        .url = url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 30000,
        .buffer_size = 4096,
        .buffer_size_tx = 2048,
        .keep_alive_enable = true,
        .max_redirection_count = 5,
    };
    esp_https_ota_config_t cfg = {.http_config = &http};
    esp_https_ota_handle_t o = NULL;
    *igual = false;
    xSemaphoreTake(s_tls, portMAX_DELAY);
    ESP_LOGI(TAG, "memória livre antes da atualização: %u", (unsigned)esp_get_free_heap_size());
    esp_err_t e = esp_https_ota_begin(&cfg, &o);
    if (e == ESP_OK) {
        // a versão publicada já é a que está a correr: não regrava
        esp_app_desc_t nova;
        if (esp_https_ota_get_img_desc(o, &nova) == ESP_OK &&
            !strcmp(nova.version, esp_app_get_description()->version)) {
            esp_https_ota_abort(o);
            xSemaphoreGive(s_tls);
            *igual = true;
            return ESP_OK;
        }
        int total = esp_https_ota_get_image_size(o), ult_p = -1;
        while ((e = esp_https_ota_perform(o)) == ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
            int pr = total > 0 ? esp_https_ota_get_image_len_read(o) * 100 / total : 0;
            if (pr / 10 != ult_p / 10) { ult_p = pr; placa_linha("$GB,OEST,BAIXA,%d", pr); }
        }
        if (e == ESP_OK && esp_https_ota_is_complete_data_received(o)) e = esp_https_ota_finish(o);
        else { esp_https_ota_abort(o); if (e == ESP_OK) e = ESP_FAIL; }
    }
    xSemaphoreGive(s_tls);
    return e;
}

static void tarefa_ota(void *a)
{
    (void)a;
    char ult[32] = "";
    nvs_handle_t h;
    size_t n = sizeof ult;
    if (nvs_open("rede", NVS_READONLY, &h) == ESP_OK) { nvs_get_str(h, "ota", ult, &n); nvs_close(h); }
    if (!strcmp(ult, s_ota_tag)) {
        placa_linha("$GB,OEST,IGUAL,100");
        s_ota_a_correr = false;
        vTaskDelete(NULL);
        return;
    }
    char url[160];
    snprintf(url, sizeof url, URL_OTA, s_ota_tag);
    esp_err_t e = ESP_FAIL;
    bool igual = false;
    // até 3 tentativas, com pausa entre elas
    for (int t = 0; t < 3; t++) {
        for (int i = 0; i < 60 && s_w != W_LIGADO; i++) vTaskDelay(pdMS_TO_TICKS(1000));
        ESP_LOGI(TAG, "a atualizar a ponte (tentativa %d): %s", t + 1, url);
        e = ota_uma_vez(url, &igual);
        if (e == ESP_OK) break;
        ESP_LOGE(TAG, "atualização falhou: %s", esp_err_to_name(e));
        vTaskDelay(pdMS_TO_TICKS(20000));
    }
    if (e == ESP_OK) {
        if (nvs_open("rede", NVS_READWRITE, &h) == ESP_OK) {
            nvs_set_str(h, "ota", s_ota_tag);
            nvs_commit(h);
            nvs_close(h);
        }
        if (igual) {
            placa_linha("$GB,OEST,IGUAL,100");
            s_ota_a_correr = false;
            vTaskDelete(NULL);
            return;
        }
        placa_linha("$GB,OEST,OK,100");
        vTaskDelay(pdMS_TO_TICKS(500));
        esp_restart();
    }
    placa_linha("$GB,OEST,ERRO,0");
    s_ota_a_correr = false;
    vTaskDelete(NULL);
}

// ------------------------------------------------------------------ comandos

bool rede_comando(char *l)
{
    char *c = l + 4;   // depois de "$GB,"
    if (!strncmp(c, "WIFI,", 5)) {
        char *a = c + 5, *b = strchr(a, ',');
        if (!b) return true;
        *b++ = 0;
        uint8_t t[100];
        size_t n = 0;
        if (b64_dec(a, t, sizeof t, &n) && n < sizeof s_ssid) { memcpy(s_ssid, t, n); s_ssid[n] = 0; }
        if (b64_dec(b, t, sizeof t, &n) && n < sizeof s_pass) { memcpy(s_pass, t, n); s_pass[n] = 0; }
        wifi_guardar();
        wifi_ligar();
        return true;
    }
    if (!strcmp(c, "WPROC")) { wifi_procurar(); return true; }
    if (!strncmp(c, "REQ,", 4)) {
        // REQ,<id>,<método>,<b64 url>,<n>
        libertar(s_montar);
        s_montar = NULL;
        char *f[4];
        char *s = c + 4;
        for (int i = 0; i < 4; i++) {
            f[i] = s;
            s = strchr(s, ',');
            if (i < 3) { if (!s) return true; *s++ = 0; }
        }
        pedido_t *p = calloc(1, sizeof *p);
        if (!p) return true;
        p->id = atoi(f[0]);
        snprintf(p->metodo, sizeof p->metodo, "%s", f[1]);
        size_t lu = strlen(f[2]), n = 0;
        p->url = malloc(lu + 1);
        if (!p->url || !b64_dec(f[2], (uint8_t *)p->url, lu, &n)) { libertar(p); return true; }
        p->url[n] = 0;
        p->cap_corpo = (size_t)atoi(f[3]);
        if (p->cap_corpo > 16384) { libertar(p); return true; }
        if (p->cap_corpo) p->corpo = malloc(p->cap_corpo + 1);
        s_montar = p;
        return true;
    }
    if (!strncmp(c, "RQB,", 4)) {
        char *b = strchr(c + 4, ',');
        if (!s_montar || !b || atoi(c + 4) != s_montar->id || !s_montar->corpo) return true;
        size_t n = 0;
        if (b64_dec(b + 1, (uint8_t *)s_montar->corpo + s_montar->n_corpo,
                    s_montar->cap_corpo - s_montar->n_corpo + 1, &n))
            s_montar->n_corpo += n;
        return true;
    }
    if (!strncmp(c, "RQE,", 4)) {
        if (!s_montar || atoi(c + 4) != s_montar->id) return true;
        pedido_t *p = s_montar;
        s_montar = NULL;
        if (p->n_corpo != p->cap_corpo || xQueueSend(s_fila, &p, 0) != pdTRUE) {
            placa_linha("$GB,RSE,%d,-1,0", p->id);
            libertar(p);
        }
        return true;
    }
    if (!strncmp(c, "OTA,", 4)) {
        if (s_ota_a_correr) return true;
        snprintf(s_ota_tag, sizeof s_ota_tag, "%s", c + 4);
        s_ota_a_correr = true;
        xTaskCreate(tarefa_ota, "ota", 8192, NULL, 4, NULL);
        return true;
    }
    return false;
}

// IP do telefone (o hotspot é a "porta de entrada" da rede da ponte)
bool rede_gateway(char *out, size_t n)
{
    if (s_w != W_LIGADO) return false;
    esp_netif_t *nif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t ip;
    if (!nif || esp_netif_get_ip_info(nif, &ip) != ESP_OK || ip.gw.addr == 0) return false;
    snprintf(out, n, IPSTR, IP2STR(&ip.gw));
    return true;
}

void rede_estado_periodico(void)
{
    char b[64];
    b64_txt(s_ssid, b, sizeof b);
    int rssi = 0;
    wifi_ap_record_t ap;
    if (s_w == W_LIGADO && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) rssi = ap.rssi;
    placa_linha("$GB,WEST,%s,%d,%s", WEST_TXT[s_w], rssi, b);
}

void rede_iniciar(void)
{
    wifi_ler();
    s_fila = xQueueCreate(2, sizeof(pedido_t *));
    s_tls = xSemaphoreCreateMutex();
    const esp_timer_create_args_t t = {.callback = retry_cb, .name = "wretry"};
    esp_timer_create(&t, &s_retry);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, eventos, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, eventos, NULL);
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_set_country_code("PT", true);
    ESP_ERROR_CHECK(esp_wifi_start());
    s_wifi_pronto = true;
    wifi_ligar();

    // a versão que está a correr arrancou: confirma-a (senão volta à anterior)
    const esp_partition_t *p = esp_ota_get_running_partition();
    esp_ota_img_states_t st;
    if (esp_ota_get_state_partition(p, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY)
        esp_ota_mark_app_valid_cancel_rollback();

    xTaskCreate(tarefa_http, "http", 8192, NULL, 5, NULL);
}
