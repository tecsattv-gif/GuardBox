// GuardBox - pedidos HTTPS simples
#include "net.h"

#include <stdlib.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"

#include "wifi.h"
#include "ponte.h"

static const char *TAG = "net";

// ---- pelo Wi-Fi da ponte (ESP32-WROOM-32D), quando o do C6 não está ligado
typedef struct {
    char *b;
    size_t n, cap, max;
} acumula_t;

static bool acumular(void *ctx, const uint8_t *d, size_t n)
{
    acumula_t *a = ctx;
    if (!a->b) return true;                 // só o código HTTP interessa
    if (a->n + n > a->cap) {
        if (a->cap >= a->max) return false;
        size_t nc = a->cap * 2;
        while (nc < a->n + n) nc *= 2;
        if (nc > a->max) nc = a->max;
        if (a->n + n > nc) return false;
        char *nb = heap_caps_realloc(a->b, nc + 1, MALLOC_CAP_SPIRAM);
        if (!nb) return false;
        a->b = nb;
        a->cap = nc;
    }
    memcpy(a->b + a->n, d, n);
    a->n += n;
    return true;
}

static int net_http_ponte(const char *metodo, const char *url, const char *corpo, char **resp, size_t *len, size_t max)
{
    acumula_t a = {0};
    if (resp) {
        a.cap = 16 * 1024 < max ? 16 * 1024 : max;
        a.max = max;
        a.b = heap_caps_malloc(a.cap + 1, MALLOC_CAP_SPIRAM);
        if (!a.b) return -1;
    }
    int st = ponte_http(metodo, url, corpo, acumular, &a, NULL);
    if (resp) {
        if (st < 0) {
            free(a.b);
        } else {
            a.b[a.n] = 0;
            *resp = a.b;
            if (len) *len = a.n;
        }
    }
    return st;
}

int net_http(const char *metodo, const char *url, const char *corpo, char **resp, size_t *len, size_t max)
{
    if (resp) *resp = NULL;
    if (len) *len = 0;
    if (!wifi_proprio_ligado()) return net_http_ponte(metodo, url, corpo, resp, len, max);
    esp_http_client_config_t cfg = {
        .url = url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 20000,
        .buffer_size = 4096,
        .buffer_size_tx = 2048,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return -1;
    esp_http_client_method_t m = HTTP_METHOD_GET;
    if (!strcmp(metodo, "POST")) m = HTTP_METHOD_POST;
    else if (!strcmp(metodo, "PATCH")) m = HTTP_METHOD_PATCH;
    else if (!strcmp(metodo, "DELETE")) m = HTTP_METHOD_DELETE;
    esp_http_client_set_method(c, m);
    esp_http_client_set_header(c, "User-Agent", "GuardBox");
    int n_corpo = corpo ? strlen(corpo) : 0;
    if (corpo) esp_http_client_set_header(c, "Content-Type", "application/json");
    int st = -1;
    if (esp_http_client_open(c, n_corpo) == ESP_OK) {
        if (n_corpo) esp_http_client_write(c, corpo, n_corpo);
        esp_http_client_fetch_headers(c);
        st = esp_http_client_get_status_code(c);
        if (resp) {
            size_t cap = 16 * 1024, n = 0;
            char *b = heap_caps_malloc(cap + 1, MALLOC_CAP_SPIRAM);
            int r;
            while (b) {
                if (n == cap) {
                    if (cap >= max) break;
                    size_t nc = cap * 2 > max ? max : cap * 2;
                    char *nb = heap_caps_realloc(b, nc + 1, MALLOC_CAP_SPIRAM);
                    if (!nb) break;
                    b = nb;
                    cap = nc;
                }
                r = esp_http_client_read(c, b + n, cap - n);
                if (r <= 0) break;
                n += r;
            }
            if (b) {
                b[n] = 0;
                *resp = b;
                if (len) *len = n;
            }
        }
    } else {
        ESP_LOGW(TAG, "sem ligacao: %s", url);
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    return st;
}
