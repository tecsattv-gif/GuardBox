// Procura rádios na internet, no catálogo aberto radio-browser.info: pelo nome e, se sobrar lugar, pelo estilo.
#include "comum.h"
#include "util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define TAG "busca"
#define CORPO_MAX (160 * 1024)
#ifndef BUSCA_SITIOS
#define BUSCA_SITIOS "https://de1.api.radio-browser.info", "https://fi1.api.radio-browser.info", "http://all.api.radio-browser.info"
#endif

static SemaphoreHandle_t s_mx;
static achada_t *s_v;
static int s_n;
static unsigned s_versao;
static bsit_t s_sit;
static volatile bool s_pede;
static char s_txt[48], s_pais[4];

static void *mem(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); }

void busca_iniciar(void)
{
    s_mx = xSemaphoreCreateMutex();
    s_v = heap_caps_calloc(BUSCA_MAX, sizeof *s_v, MALLOC_CAP_SPIRAM);
    cJSON_Hooks h = {.malloc_fn = mem, .free_fn = free};   // o JSON tem milhares de pedacinhos: fora da memória interna
    cJSON_InitHooks(&h);
}

void busca_pedir(const char *txt, const char *pais)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    snprintf(s_txt, sizeof s_txt, "%s", txt);
    snprintf(s_pais, sizeof s_pais, "%s", pais);
    s_sit = B_PROCURA;
    s_n = 0;
    s_versao++;
    s_pede = true;
    xSemaphoreGive(s_mx);
}

bool busca_pendente(void) { return s_pede; }

bsit_t busca_estado(int *n, unsigned *versao)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    bsit_t s = s_sit;
    *n = s_n;
    *versao = s_versao;
    xSemaphoreGive(s_mx);
    return s;
}

bool busca_ler(int i, achada_t *a)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    bool ok = i >= 0 && i < s_n;
    if (ok) *a = s_v[i];
    xSemaphoreGive(s_mx);
    return ok;
}

static void por_nome(char *o, size_t max, const char *t)   // sem espaços a mais e sem cortar uma letra ao meio
{
    size_t k = 0;
    while (*t && (unsigned char)*t <= ' ') t++;
    for (; *t && k + 1 < max; t++) {
        unsigned char c = *t;
        if (c < ' ') c = ' ';
        if (c == ' ' && k && o[k - 1] == ' ') continue;
        o[k++] = c;
    }
    if (*t && ((unsigned char)*t & 0xC0) == 0x80) {
        while (k && ((unsigned char)o[k - 1] & 0xC0) == 0x80) k--;
        if (k) k--;
    }
    while (k && o[k - 1] == ' ') k--;
    o[k] = 0;
}

static const char *campo(const cJSON *o, const char *n)
{
    const cJSON *c = cJSON_GetObjectItemCaseSensitive(o, n);
    return cJSON_IsString(c) && c->valuestring ? c->valuestring : "";
}

static int juntar(const cJSON *j, achada_t *v, int n)
{
    const cJSON *o;
    char u[LISTA_URL];
    cJSON_ArrayForEach(o, j) {
        if (n >= BUSCA_MAX) break;
        const cJSON *hls = cJSON_GetObjectItemCaseSensitive(o, "hls"), *br = cJSON_GetObjectItemCaseSensitive(o, "bitrate");
        const char *cod = campo(o, "codec"), *url = campo(o, "url_resolved");
        if (!url[0]) url = campo(o, "url");
        if (cJSON_IsNumber(hls) && hls->valueint) continue;
        if (strncmp(cod, "MP3", 3) && strncmp(cod, "AAC", 3)) continue;   // o que a telinha sabe tocar
        if (strlen(url) >= LISTA_URL || !url_tocavel(url, u, sizeof u)) continue;
        bool rep = false;
        for (int i = 0; i < n && !rep; i++) rep = !strcmp(v[i].url, url);
        if (rep) continue;
        por_nome(v[n].nome, LISTA_NOME, campo(o, "name"));
        if (!v[n].nome[0]) continue;
        strcpy(v[n].url, url);
        int k = cJSON_IsNumber(br) ? br->valueint : 0;
        const char *p = campo(o, "countrycode");
        if (k > 0 && k < 1000) snprintf(v[n].info, sizeof v[n].info, "%.2s  %.4s %d kbps", p, cod, k);
        else snprintf(v[n].info, sizeof v[n].info, "%.2s  %.4s", p, cod);
        n++;
    }
    return n;
}

static cJSON *pedir(const char *sitio, const char *que, const char *txt, const char *pais, char *b)
{
    static char url[420];
    size_t k = snprintf(url, sizeof url, "%s/json/stations/search?limit=%d&hidebroken=true&order=clickcount&reverse=true", sitio, BUSCA_MAX);
    if (pais[0]) k += snprintf(url + k, sizeof url - k, "&countrycode=%s", pais);
    k += snprintf(url + k, sizeof url - k, "&%s=", que);
    for (const unsigned char *t = (const unsigned char *)txt; *t && k + 4 < sizeof url; t++) {
        bool l = (*t >= 'a' && *t <= 'z') || (*t >= 'A' && *t <= 'Z') || (*t >= '0' && *t <= '9');
        k += snprintf(url + k, sizeof url - k, l ? "%c" : "%%%02X", *t);
    }
    esp_http_client_config_t c = {.url = url, .timeout_ms = 10000, .buffer_size = 2048, .user_agent = "RadioNet/" VERSAO};
    if (!strncmp(sitio, "https", 5)) c.crt_bundle_attach = esp_crt_bundle_attach;
    esp_http_client_handle_t h = esp_http_client_init(&c);
    if (!h) return NULL;
    cJSON *j = NULL;
    if (esp_http_client_open(h, 0) == ESP_OK) {
        esp_http_client_fetch_headers(h);
        int st = esp_http_client_get_status_code(h), n = 0, r = 0;
        while (n < CORPO_MAX - 1 && (r = esp_http_client_read(h, b + n, CORPO_MAX - 1 - n)) > 0) n += r;
        b[n] = 0;
        if (st == 200) j = cJSON_ParseWithLength(b, n);
        if (j && !cJSON_IsArray(j)) { cJSON_Delete(j); j = NULL; }
        ESP_LOGI(TAG, "%s: resposta %d, %d kB%s", sitio, st, n / 1024, j ? "" : ", não se percebe");
    } else ESP_LOGW(TAG, "%s não respondeu", sitio);
    esp_http_client_cleanup(h);
    return j;
}

void busca_fazer(void)
{
    static const char *const sitio[] = {BUSCA_SITIOS};
    static int bom;   // o último que respondeu
    const int ns = sizeof sitio / sizeof *sitio;
    char txt[sizeof s_txt], pais[sizeof s_pais];
    xSemaphoreTake(s_mx, portMAX_DELAY);
    strcpy(txt, s_txt);
    strcpy(pais, s_pais);
    s_pede = false;
    xSemaphoreGive(s_mx);
    char *b = mem(CORPO_MAX);
    achada_t *v = heap_caps_calloc(BUSCA_MAX, sizeof *v, MALLOC_CAP_SPIRAM);
    int n = 0;
    bool ok = false;
    if (b && v && g_wifi) for (int k = 0; k < ns && !ok && !s_pede; k++) {
        int q = (bom + k) % ns;
        cJSON *j = pedir(sitio[q], "name", txt, pais, b);
        if (!j) continue;
        ok = true;
        bom = q;
        n = juntar(j, v, 0);
        cJSON_Delete(j);
        if (n < BUSCA_MAX && !s_pede && (j = pedir(sitio[q], "tag", txt, pais, b))) { n = juntar(j, v, n); cJSON_Delete(j); }
    }
    ESP_LOGI(TAG, "\"%s\" %s: %d rádios", txt, pais, n);
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (!s_pede) {   // se entretanto pediram outra, esta já não interessa
        if (v) memcpy(s_v, v, n * sizeof *v);
        s_n = n;
        s_sit = ok ? B_FEITA : B_FALHOU;
        s_versao++;
    }
    xSemaphoreGive(s_mx);
    free(v);
    free(b);
}
