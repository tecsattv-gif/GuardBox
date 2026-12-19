// Lista de rádios do app WebRádio (Firebase, projeto WebRadio001), guardada na placa.
// A lista é a da sincronização do app: documento listas/{código}.
// Baixa ao ligar a placa, antes do Bluetooth (a ligação segura precisa de memória que depois falta).
#include "comum.h"
#include "util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "nvs.h"

#define TAG "lista"
#define FB_CHAVE   "AIzaSyB-vNW98HcJa-5RBlqWWmTkKo-tc6AW2dA"
#define FB_PROJETO "webradio001-c911b"

typedef struct { char nome[LISTA_NOME], url[LISTA_URL]; } est_t;
typedef struct { est_t *v; int n, fora; } junta_t;

static void junta(void *ctx, const char *nome, const char *url)
{
    junta_t *j = ctx;
    char u[LISTA_URL];
    if (!url_tocavel(url, u, sizeof u)) { j->fora++; ESP_LOGW(TAG, "fica de fora (HLS ou endereço grande demais): %s", nome); return; }
    if (j->n >= LISTA_MAX) { j->fora++; return; }
    snprintf(j->v[j->n].nome, LISTA_NOME, "%s", nome[0] ? nome : "Rádio");
    snprintf(j->v[j->n].url, LISTA_URL, "%s", url);   // guarda o original (https incluído)
    j->n++;
}

void lista_codigo(char *out, size_t max)
{
    out[0] = 0;
    nvs_handle_t h;
    if (nvs_open("radio", NVS_READONLY, &h) != ESP_OK) return;
    size_t n = max;
    if (nvs_get_str(h, "codigo", out, &n) != ESP_OK) out[0] = 0;
    nvs_close(h);
}

bool lista_guardar_codigo(const char *c)
{
    char k[24];
    size_t n = 0;
    for (; *c && n < sizeof k - 1; c++) {   // como o app: só letras e números, em maiúsculas
        char x = *c;
        if (x >= 'a' && x <= 'z') x -= 32;
        if ((x >= 'A' && x <= 'Z') || (x >= '0' && x <= '9')) k[n++] = x;
    }
    k[n] = 0;
    if (n && n < 12) return false;
    nvs_handle_t h;
    if (nvs_open("radio", NVS_READWRITE, &h) != ESP_OK) return false;
    if (n) nvs_set_str(h, "codigo", k);
    else nvs_erase_key(h, "codigo");
    nvs_commit(h);
    nvs_close(h);
    return true;
}

int lista_total(void)
{
    nvs_handle_t h;
    uint8_t n = 0;
    if (nvs_open("lista", NVS_READONLY, &h) != ESP_OK) return 0;
    nvs_get_u8(h, "n", &n);
    nvs_close(h);
    return n;
}

bool lista_ler(int i, char *nome, size_t nmax, char *url, size_t umax)
{
    nvs_handle_t h;
    char k[12];
    bool ok = false;
    if (nvs_open("lista", NVS_READONLY, &h) != ESP_OK) return false;
    snprintf(k, sizeof k, "u%d", i);
    size_t n = umax;
    if (nvs_get_str(h, k, url, &n) == ESP_OK) {
        ok = true;
        snprintf(k, sizeof k, "t%d", i);
        n = nmax;
        if (!nome || nvs_get_str(h, k, nome, &n) != ESP_OK) { if (nome) snprintf(nome, nmax, "Rádio %d", i + 1); }
    }
    nvs_close(h);
    return ok;
}

int lista_baixar(void)
{
    char cod[24];
    lista_codigo(cod, sizeof cod);
    if (!cod[0]) { ESP_LOGI(TAG, "sem código da lista do app (consola: codigo CODIGO-DO-APP)"); return -1; }
    junta_t j = {.v = calloc(LISTA_MAX, sizeof(est_t))};
    lparse_t *p = malloc(sizeof *p);
    char *b = malloc(1024);
    int r = -1;
    if (!j.v || !p || !b) { ESP_LOGE(TAG, "sem memória para baixar a lista"); goto fim; }
    lparse_ini(p, junta, &j);
    char url[220];
    snprintf(url, sizeof url, "https://firestore.googleapis.com/v1/projects/" FB_PROJETO
             "/databases/(default)/documents/listas/%s?key=" FB_CHAVE "&mask.fieldPaths=dados", cod);
    esp_http_client_config_t c = {.url = url, .crt_bundle_attach = esp_crt_bundle_attach, .timeout_ms = 15000, .buffer_size = 1024};
    esp_http_client_handle_t h = esp_http_client_init(&c);
    if (!h) goto fim;
    ESP_LOGI(TAG, "a baixar a lista do app (código %.4s...), memória livre %u", cod, (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT));
    if (esp_http_client_open(h, 0) == ESP_OK) {
        esp_http_client_fetch_headers(h);
        int st = esp_http_client_get_status_code(h);
        if (st == 200) {
            int k, total = 0;
            while ((k = esp_http_client_read(h, b, 1024)) > 0) { lparse_dar(p, b, k); total += k; }
            ESP_LOGI(TAG, "recebidos %d kB, %d rádios (%d ficaram de fora)", total / 1024, j.n, j.fora);
            if (k == 0 && p->fase == 4) r = j.n;
            else ESP_LOGW(TAG, "a lista chegou incompleta; fica a que estava guardada");
        } else if (st == 404) ESP_LOGW(TAG, "não existe lista com o código %s (confira no app: Configurações > Geral > Sincronizar celulares)", cod);
        else ESP_LOGW(TAG, "o Firebase respondeu %d", st);
    } else ESP_LOGW(TAG, "não consegui ligar ao Firebase");
    esp_http_client_cleanup(h);

    if (r > 0) {   // troca a lista guardada pela nova
        nvs_handle_t n;
        if (nvs_open("lista", NVS_READWRITE, &n) == ESP_OK) {
            nvs_erase_all(n);
            char k[12];
            int g = 0;
            for (int i = 0; i < j.n; i++) {
                snprintf(k, sizeof k, "u%d", g);
                if (nvs_set_str(n, k, j.v[i].url) != ESP_OK) { ESP_LOGW(TAG, "memória das definições cheia: guardadas %d rádios", g); break; }
                snprintf(k, sizeof k, "t%d", g);
                nvs_set_str(n, k, j.v[i].nome);
                g++;
            }
            nvs_set_u8(n, "n", g);
            nvs_commit(n);
            nvs_close(n);
            r = g;
        }
    }
fim:
    free(b);
    free(p);
    free(j.v);
    return r;
}
