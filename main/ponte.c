// GuardBox - ligação à ESP32 da ponte (pasta ponte/ do repositório).
// A ponte fala com o tacógrafo pelo Bluetooth clássico e, pelo Wi-Fi dela,
// faz os pedidos à internet da placa (GitHub, Firebase, base de radares).
// Tudo passa por linhas de texto "$GB,..." nesta UART.
// Os dados recebidos do tacógrafo ficam também gravados no cartão SD
// (gb/dtco_dados.txt) para se poder estudar o formato.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_rom_crc.h"
#include "mbedtls/base64.h"
#include "sdkconfig.h"
#include "ponte.h"
#include "sdcard.h"
#include "esp_http_client.h"
#include "esp_netif.h"
#include "wifi.h"

#define TAG          "ponte"
#define PONTE_UART   CONFIG_GUARDBOX_PONTE_UART_NUM
#define PONTE_TX     CONFIG_GUARDBOX_PONTE_TX_PIN
#define PONTE_RX     CONFIG_GUARDBOX_PONTE_RX_PIN
#define PONTE_BAUD   921600
#define MAX_REDES    20

static ponte_info_t s_info;
static int64_t s_ult_contacto = 0;
static SemaphoreHandle_t s_mx, s_tx;
static bool s_iniciada = false;

// Wi-Fi
static char s_cfg_ssid[33] = "", s_cfg_pass[65] = "";
static bool s_cfg_tem = false, s_cfg_forcar = false;
static int64_t s_cfg_enviado = 0;
static ponte_rede_t s_redes[MAX_REDES];
static int s_n_redes = 0;
static volatile bool s_procurando = false;

// dados do tacógrafo: último valor de cada DID
#define MAX_TD 32
static struct { uint16_t did; uint8_t n; uint8_t v[12]; int64_t t; } s_td[MAX_TD];
static int s_n_td = 0;

// atualização da ponte pedida pela placa
static char s_auto_tag[24] = "";
static bool s_auto_enviado = false;
static volatile int64_t s_ota_pausa_ate = 0;   // até lá, os pedidos à internet esperam

// pedido HTTP em curso (um de cada vez)
static SemaphoreHandle_t s_http_mx, s_http_fim;
static volatile int s_req_id = 0;
static ponte_dados_cb s_req_cb;
static void *s_req_ctx;
static volatile int s_req_st;
static volatile long long s_req_tam;
static volatile size_t s_req_recebido;
static volatile bool s_req_falhou;
static volatile int64_t s_req_ativo;

static void enviar_n(const char *l, size_t n)
{
    if (!s_iniciada) return;
    xSemaphoreTake(s_tx, portMAX_DELAY);
    uart_write_bytes(PONTE_UART, l, n);
    uart_write_bytes(PONTE_UART, "\n", 1);
    xSemaphoreGive(s_tx);
}

static void enviar(const char *l) { enviar_n(l, strlen(l)); }

static void b64(const void *in, size_t n, char *out, size_t max)
{
    size_t k = 0;
    if (mbedtls_base64_encode((unsigned char *)out, max, &k, in, n) != 0) k = 0;
    out[k] = 0;
}

static int hexv(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// TD,<did>,<hex>  (com s_mx já tomado)
static void guardar_td(const char *c)
{
    uint16_t did = (uint16_t)strtoul(c, NULL, 16);
    const char *h = strchr(c, ',');
    if (!h) return;
    h++;
    int i = 0;
    for (; i < s_n_td; i++) if (s_td[i].did == did) break;
    if (i == s_n_td) {
        if (s_n_td >= MAX_TD) return;
        s_n_td++;
    }
    s_td[i].did = did;
    int n = 0;
    for (; h[0] && h[1] && n < (int)sizeof s_td[i].v; h += 2) {
        int a = hexv(h[0]), b = hexv(h[1]);
        if (a < 0 || b < 0) break;
        s_td[i].v[n++] = (uint8_t)(a << 4 | b);
    }
    s_td[i].n = (uint8_t)n;
    s_td[i].t = esp_timer_get_time();
}

static void gravar_sd(const char *hex)
{
    if (!sdcard_montado()) return;
    static bool pasta = false;
    if (!pasta) pasta = sdcard_criar_pasta(SDCARD_RAIZ "/gb");
    FILE *f = fopen(SDCARD_RAIZ "/gb/dtco_dados.txt", "a");
    if (!f) return;
    fprintf(f, "%lld %s\n", (long long)(esp_timer_get_time() / 1000), hex);
    fclose(f);
}

// ------------------------------------------------------------------ respostas HTTP

static void dados_http(char *c)
{
    // RSD,<id>,<crc>,<b64>
    char *a = strchr(c, ','), *b;
    if (!a) return;
    int id = atoi(c);
    if (id != s_req_id) return;
    b = strchr(a + 1, ',');
    if (!b) { s_req_falhou = true; return; }
    unsigned long crc = strtoul(a + 1, NULL, 16);
    static uint8_t buf[400];
    size_t n = 0;
    if (mbedtls_base64_decode(buf, sizeof buf, &n, (const unsigned char *)b + 1, strlen(b + 1)) != 0 ||
        esp_rom_crc32_le(0, buf, n) != crc) {
        ESP_LOGW(TAG, "dados estragados no pedido %d", id);
        s_req_falhou = true;
        return;
    }
    s_req_ativo = esp_timer_get_time();
    s_req_recebido += n;
    if (!s_req_falhou && s_req_cb && !s_req_cb(s_req_ctx, buf, n)) s_req_falhou = true;
}

// ------------------------------------------------------------------ linhas da ponte

static void tratar(char *l)
{
    if (strncmp(l, "$GB,", 4) != 0) return;
    char *c = l + 4;
    if (!strncmp(c, "RSD,", 4)) {        // o mais frequente: fora do mutex
        s_ult_contacto = esp_timer_get_time();
        dados_http(c + 4);
        return;
    }
    xSemaphoreTake(s_mx, portMAX_DELAY);
    s_ult_contacto = esp_timer_get_time();
    if (!strncmp(c, "VER,", 4)) {
        snprintf(s_info.versao, sizeof s_info.versao, "%s", c + 4);
    } else if (!strncmp(c, "EST,", 4)) {
        char *est = c + 4;
        char *det = strchr(est, ',');
        if (det) *det++ = 0;
        snprintf(s_info.estado, sizeof s_info.estado, "%s", est);
        snprintf(s_info.detalhe, sizeof s_info.detalhe, "%s", det ? det : "");
        if (strcmp(est, "PIN") != 0) s_info.pede_pin = false;
        if (!strcmp(est, "LIGADO") || !strcmp(est, "PROCURA")) s_info.numero[0] = 0;   // código já usado
        if (!strcmp(est, "PROCURA")) s_info.vistos[0] = 0;
        if (!strcmp(est, "ERRO") && det && det[0]) snprintf(s_info.ult_erro, sizeof s_info.ult_erro, "%s", det);
        if (!strcmp(est, "LIGADO")) s_info.ult_erro[0] = 0;
    } else if (!strncmp(c, "PIN?", 4)) {
        s_info.pede_pin = true;
    } else if (!strncmp(c, "NUM,", 4)) {
        snprintf(s_info.numero, sizeof s_info.numero, "%s", c + 4);
    } else if (!strncmp(c, "VIS,", 4)) {
        char *nome = strchr(c + 4, ',');
        nome = nome ? nome + 1 : c + 4;
        size_t u = strlen(s_info.vistos);
        if (u + strlen(nome) + 4 < sizeof s_info.vistos)
            snprintf(s_info.vistos + u, sizeof s_info.vistos - u, "%s%s", u ? ", " : "", nome);
    } else if (!strncmp(c, "TD,", 3)) {
        guardar_td(c + 3);
    } else if (!strncmp(c, "DAD,", 4)) {
        const char *hex = c + 4;
        s_info.bytes += strlen(hex) / 2;
        s_info.ult_dado_us = esp_timer_get_time();
        snprintf(s_info.ult_hex, sizeof s_info.ult_hex, "%s", hex);
        xSemaphoreGive(s_mx);
        ESP_LOGI(TAG, "DTCO: %s", hex);
        gravar_sd(hex);
        return;
    } else if (!strncmp(c, "WEST,", 5)) {
        // WEST,<estado>,<rssi>,<b64 ssid>
        char *e = c + 5, *r = strchr(e, ','), *s = r ? strchr(r + 1, ',') : NULL;
        if (r) *r++ = 0;
        if (s) *s++ = 0;
        snprintf(s_info.wifi, sizeof s_info.wifi, "%s", e);
        s_info.wifi_rssi = r ? atoi(r) : 0;
        size_t n = 0;
        uint8_t t[40];
        if (s && mbedtls_base64_decode(t, sizeof t - 1, &n, (unsigned char *)s, strlen(s)) == 0 && n < 33) {
            memcpy(s_info.wifi_ssid, t, n);
            s_info.wifi_ssid[n] = 0;
        }
    } else if (!strncmp(c, "WREDE,", 6)) {
        // WREDE,<rssi>,<prot>,<b64 ssid>
        char *r = c + 6, *p = strchr(r, ','), *s = p ? strchr(p + 1, ',') : NULL;
        size_t n = 0;
        uint8_t t[40];
        if (p && s && s_n_redes < MAX_REDES &&
            mbedtls_base64_decode(t, sizeof t - 1, &n, (unsigned char *)s + 1, strlen(s + 1)) == 0 && n < 33) {
            ponte_rede_t *x = &s_redes[s_n_redes++];
            memcpy(x->ssid, t, n);
            x->ssid[n] = 0;
            x->rssi = (int8_t)atoi(r);
            x->protegida = atoi(p + 1) != 0;
        }
    } else if (!strncmp(c, "WFIM", 4)) {
        s_procurando = false;
    } else if (!strncmp(c, "RSL,", 4)) {
        char *a = strchr(c + 4, ',');
        if (a && atoi(c + 4) == s_req_id) s_req_tam = atoll(a + 1);
    } else if (!strncmp(c, "RSE,", 4)) {
        // RSE,<id>,<código>,<total>
        char *a = strchr(c + 4, ','), *b = a ? strchr(a + 1, ',') : NULL;
        if (a && b && atoi(c + 4) == s_req_id) {
            s_req_st = atoi(a + 1);
            if ((size_t)atoll(b + 1) != s_req_recebido) {
                ESP_LOGW(TAG, "pedido %d: faltam dados (%u de %lld)", s_req_id, (unsigned)s_req_recebido, atoll(b + 1));
                s_req_falhou = true;
            }
            xSemaphoreGive(s_http_fim);
        }
    } else if (!strncmp(c, "OEST,", 5)) {
        char *e = c + 5, *p = strchr(e, ',');
        if (p) *p++ = 0;
        if (!strcmp(e, "BAIXA")) {
            snprintf(s_info.ota, sizeof s_info.ota, "a atualizar %s%%", p ? p : "?");
            s_ota_pausa_ate = esp_timer_get_time() + 40000000;
        } else {
            if (!strcmp(e, "OK")) snprintf(s_info.ota, sizeof s_info.ota, "atualizada");
            else if (!strcmp(e, "ERRO")) snprintf(s_info.ota, sizeof s_info.ota, "atualização falhou");
            else s_info.ota[0] = 0;
            s_ota_pausa_ate = 0;
        }
    }
    xSemaphoreGive(s_mx);
}

// manda a rede escolhida à ponte quando ela ainda não a tem
static void sincronizar_wifi(void)
{
    if (!s_cfg_tem) return;
    int64_t agora = esp_timer_get_time();
    bool presente = s_ult_contacto && agora - s_ult_contacto < 6000000;
    if (!presente || agora - s_cfg_enviado < 10000000) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    bool diferente = strcmp(s_info.wifi_ssid, s_cfg_ssid) != 0 || s_info.wifi[0] == 0;
    xSemaphoreGive(s_mx);
    if (!diferente && !s_cfg_forcar) return;
    char a[64], b[100], l[200];
    b64(s_cfg_ssid, strlen(s_cfg_ssid), a, sizeof a);
    b64(s_cfg_pass, strlen(s_cfg_pass), b, sizeof b);
    snprintf(l, sizeof l, "$GB,WIFI,%s,%s", a, b);
    enviar(l);
    s_cfg_enviado = agora;
    s_cfg_forcar = false;
}

static void tarefa(void *arg)
{
    (void)arg;
    static char linha[1200];
    int pos = 0;
    static uint8_t buf[512];
    int64_t ult_sync = 0;
    while (true) {
        int n = uart_read_bytes(PONTE_UART, buf, sizeof buf, pdMS_TO_TICKS(50));
        for (int i = 0; i < n; i++) {
            char ch = (char)buf[i];
            if (ch == '\r') continue;
            if (ch == '\n') {
                linha[pos] = 0;
                if (pos) tratar(linha);
                pos = 0;
            } else if (pos < (int)sizeof linha - 1) {
                linha[pos++] = ch;
            } else {
                pos = 0;
                if (s_req_id) s_req_falhou = true;   // linha perdida no meio de um pedido
            }
        }
        int64_t agora = esp_timer_get_time();
        if (agora - ult_sync > 1000000) {
            ult_sync = agora;
            sincronizar_wifi();
            // 90 s depois de arrancar (com a ponte no Wi-Fi), pede-lhe que se atualize
            // para a mesma versão do GuardBox; ela não regrava se já a tiver.
            if (s_auto_tag[0] && !s_auto_enviado && agora > 90000000 && ponte_wifi_ligado() && !s_req_id) {
                s_auto_enviado = true;
                s_ota_pausa_ate = agora + 60000000;
                ponte_atualizar_ponte(s_auto_tag);
            }
        }
    }
}

// ------------------------------------------------------------------ 0.8.8: dados do tacógrafo pelo Wi-Fi da própria placa
// Se o Wi-Fi da placa (ESP32-C6) estiver ligado ao hotspot, a placa pede ela
// mesma os dados à app TacoGuard do telefone, sem precisar da ponte.

static char s_tp_buf[3072];
static int s_tp_n;
static volatile int64_t s_tp_ult = 0;   // última vez que a app respondeu com dados

static esp_err_t tp_evento(esp_http_client_event_t *ev)
{
    if (ev->event_id == HTTP_EVENT_ON_DATA && ev->data_len > 0) {
        int k = ev->data_len;
        if (s_tp_n + k > (int)sizeof s_tp_buf - 1) k = (int)sizeof s_tp_buf - 1 - s_tp_n;
        if (k > 0) { memcpy(s_tp_buf + s_tp_n, ev->data, k); s_tp_n += k; }
    }
    return ESP_OK;
}

static void tarefa_tel_propria(void *arg)
{
    (void)arg;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        if (!wifi_proprio_ligado()) continue;
        esp_netif_t *nif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        esp_netif_ip_info_t ip;
        if (!nif || esp_netif_get_ip_info(nif, &ip) != ESP_OK || ip.gw.addr == 0) continue;
        char url[48];
        snprintf(url, sizeof url, "http://" IPSTR ":47800/", IP2STR(&ip.gw));
        esp_http_client_config_t cfg = {.url = url, .timeout_ms = 1500, .event_handler = tp_evento};
        s_tp_n = 0;
        esp_http_client_handle_t c = esp_http_client_init(&cfg);
        if (!c) continue;
        int st = esp_http_client_perform(c) == ESP_OK ? esp_http_client_get_status_code(c) : -1;
        esp_http_client_cleanup(c);
        if (st != 200) continue;
        s_tp_buf[s_tp_n] = 0;
        int n = 0;
        xSemaphoreTake(s_mx, portMAX_DELAY);
        for (char *l = strtok(s_tp_buf, "\n"); l; l = strtok(NULL, "\n")) {
            size_t len = strlen(l);
            if (len && l[len - 1] == '\r') l[--len] = 0;
            if (strncmp(l, "TD,", 3) != 0) continue;
            char *a = strchr(l + 3, ','), *b = a ? strchr(a + 1, ',') : NULL;
            if (!a) continue;
            if (b) *b = 0;
            guardar_td(l + 3);
            n++;
        }
        xSemaphoreGive(s_mx);
        if (n) s_tp_ult = esp_timer_get_time();
    }
}

bool ponte_tacho_pela_placa(void)
{
    return s_tp_ult && esp_timer_get_time() - s_tp_ult < 10000000;
}

void ponte_iniciar(bool com_fios)
{
    s_mx = xSemaphoreCreateMutex();
    s_tx = xSemaphoreCreateMutex();
    s_http_mx = xSemaphoreCreateMutex();
    s_http_fim = xSemaphoreCreateBinary();
    snprintf(s_info.estado, sizeof s_info.estado, "-");
    xTaskCreate(tarefa_tel_propria, "tel", 6144, NULL, 5, NULL);
    if (!com_fios) return;
    const uart_config_t cfg = {
        .baud_rate = PONTE_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    if (uart_driver_install(PONTE_UART, 32768, 4096, 0, NULL, 0) != ESP_OK) {
        ESP_LOGE(TAG, "UART da ponte não iniciou");
        return;
    }
    uart_param_config(PONTE_UART, &cfg);
    uart_set_pin(PONTE_UART, PONTE_TX, PONTE_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    // sem ponte ligada o pino RX fica no ar: puxa para cima para não ler lixo
    gpio_pullup_en(PONTE_RX);
    s_iniciada = true;
    xTaskCreate(tarefa, "ponte", 6144, NULL, 7, NULL);
    ESP_LOGI(TAG, "à escuta da ponte (TX GPIO%d, RX GPIO%d, %d baud)", PONTE_TX, PONTE_RX, PONTE_BAUD);
}

void ponte_info(ponte_info_t *out)
{
    if (!s_mx) { memset(out, 0, sizeof *out); return; }
    xSemaphoreTake(s_mx, portMAX_DELAY);
    *out = s_info;
    out->presente = s_ult_contacto && (esp_timer_get_time() - s_ult_contacto) < 6000000;
    xSemaphoreGive(s_mx);
}

void ponte_enviar_pin(const char *digitos)
{
    char l[40];
    snprintf(l, sizeof l, "$GB,PIN,%s", digitos);
    enviar(l);
    if (s_mx) {
        xSemaphoreTake(s_mx, portMAX_DELAY);
        s_info.pede_pin = false;
        xSemaphoreGive(s_mx);
    }
}

void ponte_esquecer(void) { enviar("$GB,ESQ"); }
void ponte_procurar(void) { enviar("$GB,PROC"); }

// ------------------------------------------------------------------ Wi-Fi da ponte

bool ponte_wifi_ligado(void)
{
    ponte_info_t i;
    ponte_info(&i);
    return i.presente && !strcmp(i.wifi, "LIGADO");
}

int8_t ponte_wifi_rssi(void)
{
    ponte_info_t i;
    ponte_info(&i);
    return (int8_t)i.wifi_rssi;
}

void ponte_wifi_config(const char *ssid, const char *pass, bool forcar)
{
    snprintf(s_cfg_ssid, sizeof s_cfg_ssid, "%s", ssid ? ssid : "");
    snprintf(s_cfg_pass, sizeof s_cfg_pass, "%s", pass ? pass : "");
    s_cfg_tem = true;
    if (forcar) {
        s_cfg_forcar = true;
        s_cfg_enviado = 0;
    }
}

bool ponte_wifi_procurar(void)
{
    ponte_info_t i;
    ponte_info(&i);
    if (!i.presente) return false;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    s_n_redes = 0;
    xSemaphoreGive(s_mx);
    s_procurando = true;
    enviar("$GB,WPROC");
    return true;
}

bool ponte_wifi_a_procurar(void) { return s_procurando; }

int ponte_wifi_resultados(ponte_rede_t *out, int max)
{
    if (!s_mx) return 0;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    int n = s_n_redes < max ? s_n_redes : max;
    memcpy(out, s_redes, n * sizeof *out);
    xSemaphoreGive(s_mx);
    return n;
}

// ------------------------------------------------------------------ internet pela ponte

int ponte_http(const char *metodo, const char *url, const char *corpo,
               ponte_dados_cb cb, void *ctx, long long *tamanho)
{
    if (tamanho) *tamanho = -1;
    if (!s_iniciada || !ponte_wifi_ligado()) return -1;
    // a ponte está a atualizar-se: não lhe pede nada agora (tenta-se mais tarde)
    if (esp_timer_get_time() < s_ota_pausa_ate) return -1;
    xSemaphoreTake(s_http_mx, portMAX_DELAY);
    static int id = 0;
    id = id % 9999 + 1;
    s_req_cb = cb;
    s_req_ctx = ctx;
    s_req_st = -1;
    s_req_tam = -1;
    s_req_recebido = 0;
    s_req_falhou = false;
    s_req_ativo = esp_timer_get_time();
    xSemaphoreTake(s_http_fim, 0);   // limpa um fim antigo
    s_req_id = id;

    size_t nu = strlen(url), nc = corpo ? strlen(corpo) : 0;
    size_t cap = nu * 4 / 3 + 64;
    char *l = malloc(cap > 600 ? cap : 600);
    if (!l) { s_req_id = 0; xSemaphoreGive(s_http_mx); return -1; }
    int p = snprintf(l, 64, "$GB,REQ,%d,%s,", id, metodo);
    size_t k = 0;
    mbedtls_base64_encode((unsigned char *)l + p, cap - p - 16, &k, (const unsigned char *)url, nu);
    p += k;
    p += snprintf(l + p, cap - p, ",%u", (unsigned)nc);
    enviar_n(l, p);
    for (size_t o = 0; o < nc; o += 384) {
        size_t m = nc - o > 384 ? 384 : nc - o;
        int q = snprintf(l, 32, "$GB,RQB,%d,", id);
        size_t kk = 0;
        mbedtls_base64_encode((unsigned char *)l + q, 600 - q, &kk, (const unsigned char *)corpo + o, m);
        enviar_n(l, q + kk);
    }
    snprintf(l, 32, "$GB,RQE,%d", id);
    enviar(l);
    free(l);

    // espera o fim; desiste se a ponte ficar 30 s calada
    bool fim = false;
    while (!fim) {
        if (xSemaphoreTake(s_http_fim, pdMS_TO_TICKS(1000)) == pdTRUE) { fim = true; break; }
        if (esp_timer_get_time() - s_req_ativo > 30000000) break;
    }
    int st = (fim && !s_req_falhou) ? s_req_st : -1;
    if (tamanho) *tamanho = s_req_tam;
    s_req_id = 0;
    xSemaphoreGive(s_http_mx);
    if (!fim) ESP_LOGW(TAG, "pedido sem resposta da ponte: %s", url);
    return st;
}

void ponte_atualizar_ponte(const char *tag)
{
    char l[48];
    snprintf(l, sizeof l, "$GB,OTA,%s", tag);
    enviar(l);
}

void ponte_auto_atualizar(const char *tag)
{
    snprintf(s_auto_tag, sizeof s_auto_tag, "%s", tag);
}

// ------------------------------------------------------------------ dados do tacógrafo

int ponte_tacho_valor(uint16_t did, uint8_t *out, int max, int max_s)
{
    if (!s_mx) return 0;
    int n = 0;
    int64_t agora = esp_timer_get_time();
    xSemaphoreTake(s_mx, portMAX_DELAY);
    for (int i = 0; i < s_n_td; i++) {
        if (s_td[i].did != did) continue;
        if (agora - s_td[i].t <= (int64_t)max_s * 1000000) {
            n = s_td[i].n < max ? s_td[i].n : max;
            memcpy(out, s_td[i].v, n);
        }
        break;
    }
    xSemaphoreGive(s_mx);
    return n;
}

bool ponte_tacho_minutos(uint16_t did, int *min)
{
    uint8_t v[4];
    if (ponte_tacho_valor(did, v, sizeof v, 180) != 2) return false;
    int n = v[0] << 8 | v[1];
    if (n >= 0xFB00) return false;
    *min = n;
    return true;
}

int ponte_tacho_atividade(void) { return ponte_tacho_atividade_ate(120); }

int ponte_tacho_atividade_ate(int max_s)
{
    uint8_t v[2];
    if (ponte_tacho_valor(0xF903, v, sizeof v, max_s) < 1) return -1;
    return v[0] <= 3 ? v[0] : -1;
}
