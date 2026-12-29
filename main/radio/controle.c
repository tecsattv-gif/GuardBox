// Controle pelo telefone: página na própria telinha, para quem está na mesma rede e tem o código (QR em Ajustes > Telefone).
// O servidor corre com a pilha na PSRAM, por isso nunca toca na flash: só lê cópias em memória e põe ordens numa fila.
// Quem grava, muda de rádio e refaz a lista é a tarefa principal (controle_passo).
#include "comum.h"
#include "util.h"
#include "dsp.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#define TAG "controle"
extern const char PAG_I[] asm("_binary_controle_html_start");
extern const uint8_t ICO_I[] asm("_binary_icone_png_start"), ICO_F[] asm("_binary_icone_png_end");   // o ícone do app WebRádio

typedef enum { O_ANT, O_PROX, O_TOCA, O_IR, O_FAV, O_SO, O_VOL, O_VOLG, O_EQ, O_EQG, O_PRE, O_N } ord_t;
static const char *const nomes[O_N] = {"ant", "prox", "toca", "ir", "fav", "so", "vol", "volg", "eq", "eqg", "pre"};
typedef struct { uint8_t o; int16_t v, b; } ped_t;

static QueueHandle_t s_fila;
static SemaphoreHandle_t s_mx;
static httpd_handle_t s_h;
static volatile bool s_quer;
static char s_cod[7];
static char *s_lista;                 // JSON pronto a mandar
static volatile unsigned s_vl;        // número da lista que está em s_lista
static unsigned s_vr = ~0u, s_vf = ~0u;

// ------------------------------------------------------------ código de acesso
static void por_codigo(uint32_t n)
{
    static const char a[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";   // sem I, O, 0 e 1, que se confundem
    char c[7] = {0};
    for (int i = 0; i < 6; i++, n >>= 5) c[i] = a[n & 31];
    xSemaphoreTake(s_mx, portMAX_DELAY);
    memcpy(s_cod, c, sizeof s_cod);
    xSemaphoreGive(s_mx);
}
void controle_novo_codigo(void)
{
    int n = (esp_random() & 0x3fffffff) | 1;
    num_gravar("ctlcod", n);
    por_codigo(n);
}
void controle_codigo(char o[7])
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    memcpy(o, s_cod, 7);
    xSemaphoreGive(s_mx);
}
void controle_ligar(bool sim) { s_quer = sim; num_gravar("ctl", sim); }
bool controle_ligado(void) { return s_quer; }
bool controle_novo(void) { return num_ler("ctl", -1) < 0; }
bool controle_ip(char *o, size_t n)
{
    esp_netif_ip_info_t i;
    esp_netif_t *f = esp_netif_get_default_netif();
    if (!g_wifi || !f || esp_netif_get_ip_info(f, &i) != ESP_OK || !i.ip.addr) return false;
    snprintf(o, n, IPSTR, IP2STR(&i.ip));
    return true;
}

// ------------------------------------------------------------ servidor
static bool entra(httpd_req_t *r)
{
    char c[8] = "", k[7];
    controle_codigo(k);
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    if (httpd_req_get_hdr_value_str(r, "X-Codigo", c, sizeof c) == ESP_OK && !strcmp(c, k)) return true;
    vTaskDelay(pdMS_TO_TICKS(400));   // quem anda a adivinhar vai devagar
    httpd_resp_set_status(r, "401 Unauthorized");
    httpd_resp_sendstr(r, "codigo");
    return false;
}

static esp_err_t h_pag(httpd_req_t *r)
{
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    httpd_resp_set_hdr(r, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(r, "Content-Security-Policy", "default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; connect-src 'self'; img-src 'self'; manifest-src 'self'; form-action 'none'; base-uri 'none'");
    return httpd_resp_send(r, PAG_I, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t h_icone(httpd_req_t *r)
{
    httpd_resp_set_type(r, "image/png");
    httpd_resp_set_hdr(r, "Cache-Control", "max-age=86400");
    return httpd_resp_send(r, (const char *)ICO_I, ICO_F - ICO_I);
}

static esp_err_t h_atalho(httpd_req_t *r)   // nome e ícone do atalho na tela inicial
{
    httpd_resp_set_type(r, "application/manifest+json");
    return httpd_resp_sendstr(r, "{\"name\":\"RadioNet\",\"short_name\":\"RadioNet\",\"start_url\":\"/\",\"display\":\"standalone\",\"background_color\":\"#06122a\",\"theme_color\":\"#06122a\","
                                 "\"icons\":[{\"src\":\"/i.png\",\"sizes\":\"192x192\",\"type\":\"image/png\",\"purpose\":\"any\"},{\"src\":\"/i.png\",\"sizes\":\"192x192\",\"type\":\"image/png\",\"purpose\":\"maskable\"}]}");
}

static esp_err_t h_estado(httpd_req_t *r)
{
    if (!entra(r)) return ESP_OK;
    radio_t e;
    char o[700], n[100], m[260], b[84];
    int8_t q[EQ_N];
    radio_estado(&e);
    ui_eq_ler(q);
    json_txt(e.nome, n, sizeof n);
    json_txt(e.musica, m, sizeof m);
    json_txt(lig_nome(), b, sizeof b);
    snprintf(o, sizeof o, "{\"e\":%d,\"t\":%d,\"i\":%d,\"n\":%d,\"av\":%d,\"nome\":\"%s\",\"m\":\"%s\",\"v\":%d,\"bt\":%d,\"bn\":\"%s\",\"es\":%d,\"fs\":%d,\"l\":%u,\"q\":[%d,%d,%d,%d,%d]}",
             e.est, radio_a_tocar(), e.idx, e.n, e.avulsa, n, m, radio_volume_atual(), lig_ativa(), b, lig_espera(), fav_so(), s_vl, q[0], q[1], q[2], q[3], q[4]);
    httpd_resp_set_type(r, "application/json");
    return httpd_resp_sendstr(r, o);
}

static esp_err_t h_lista(httpd_req_t *r)
{
    if (!entra(r)) return ESP_OK;
    xSemaphoreTake(s_mx, portMAX_DELAY);   // cópia: a rede pode demorar, e a tarefa principal não espera por ela
    size_t n = s_lista ? strlen(s_lista) + 1 : 0;
    char *c = n ? heap_caps_malloc(n, MALLOC_CAP_SPIRAM) : NULL;
    if (c) memcpy(c, s_lista, n);
    xSemaphoreGive(s_mx);
    if (!c) return httpd_resp_send_500(r);
    httpd_resp_set_type(r, "application/json");
    esp_err_t e = httpd_resp_send(r, c, n - 1);
    free(c);
    return e;
}

static esp_err_t h_ordem(httpd_req_t *r)
{
    if (!entra(r)) return ESP_OK;
    char q[64], x[8] = "", v[8] = "0", b[8] = "0", l[12] = "0";
    ped_t p = {.o = O_N};
    if (httpd_req_get_url_query_str(r, q, sizeof q) == ESP_OK && httpd_query_key_value(q, "x", x, sizeof x) == ESP_OK)
        for (int i = 0; i < O_N; i++) if (!strcmp(nomes[i], x)) p.o = i;
    if (p.o == O_N) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "ordem");
    httpd_query_key_value(q, "v", v, sizeof v);
    httpd_query_key_value(q, "b", b, sizeof b);
    httpd_query_key_value(q, "l", l, sizeof l);
    p.v = atoi(v);
    p.b = atoi(b);
    if ((p.o == O_IR || p.o == O_FAV) && strtoul(l, NULL, 10) != s_vl) {   // o número já pode ser de outra rádio
        httpd_resp_set_status(r, "409 Conflict");
        return httpd_resp_sendstr(r, "lista");
    }
    if (xQueueSend(s_fila, &p, pdMS_TO_TICKS(500)) != pdTRUE) return httpd_resp_send_500(r);
    return httpd_resp_sendstr(r, "ok");
}

static void comecar(void)
{
    httpd_config_t c = HTTPD_DEFAULT_CONFIG();
    c.stack_size = 8192;
    c.task_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    c.task_priority = 3;                 // abaixo do som e da tela
    c.max_open_sockets = 4;
    c.lru_purge_enable = true;
    if (httpd_start(&s_h, &c) != ESP_OK) { s_h = NULL; ESP_LOGE(TAG, "o servidor não arrancou"); return; }
    static const httpd_uri_t u[] = {
        {.uri = "/", .method = HTTP_GET, .handler = h_pag},
        {.uri = "/i.png", .method = HTTP_GET, .handler = h_icone},
        {.uri = "/m.json", .method = HTTP_GET, .handler = h_atalho},
        {.uri = "/e", .method = HTTP_GET, .handler = h_estado},
        {.uri = "/l", .method = HTTP_GET, .handler = h_lista},
        {.uri = "/o", .method = HTTP_POST, .handler = h_ordem},
    };
    for (int i = 0; i < 6; i++) httpd_register_uri_handler(s_h, &u[i]);
    ESP_LOGI(TAG, "ligado");
}

// ------------------------------------------------------------ tarefa principal
static void refazer(int total)
{
    size_t max = 40 + total * (2 * LISTA_NOME + 8), k;
    char *o = heap_caps_malloc(max, MALLOC_CAP_SPIRAM), nome[LISTA_NOME], t[2 * LISTA_NOME + 4];
    char *url = heap_caps_malloc(LISTA_URL, MALLOC_CAP_SPIRAM);
    if (!o || !url) { free(o); free(url); return; }
    unsigned v = s_vl + 1;
    k = snprintf(o, max, "{\"l\":%u,\"r\":[", v);
    for (int i = 0; i < total; i++) {
        if (!lista_ler(i, nome, sizeof nome, url, LISTA_URL)) break;
        json_txt(nome, t, sizeof t);
        k += snprintf(o + k, max - k, "%s[\"%s\",%d]", i ? "," : "", t, fav_url(url));
    }
    snprintf(o + k, max - k, "]}");
    free(url);
    xSemaphoreTake(s_mx, portMAX_DELAY);
    char *velha = s_lista;
    s_lista = o;
    s_vl = v;
    xSemaphoreGive(s_mx);
    free(velha);
}

static void fazer(const ped_t *p)
{
    bool g = p->o == O_VOLG || p->o == O_EQG;
    switch (p->o) {
    case O_ANT: radio_mudar(-1); break;
    case O_PROX: radio_mudar(1); break;
    case O_TOCA: radio_tocar(p->v != 0); break;
    case O_IR: if (p->v >= 0 && p->v < lista_total()) radio_ir(p->v); break;
    case O_FAV: fav_trocar(p->v); break;
    case O_SO: fav_so_por(p->v != 0); break;
    case O_VOL: case O_VOLG: radio_volume(p->v); if (g) radio_volume_guardar(); break;
    case O_EQ: case O_EQG: ui_eq(p->b, p->v, g); break;
    case O_PRE: ui_eq_pronto(p->v); break;
    }
}

void controle_iniciar(void)
{
    s_mx = xSemaphoreCreateMutex();
    s_fila = xQueueCreate(16, sizeof(ped_t));
    int n = num_ler("ctlcod", 0);
    if (n) por_codigo(n); else controle_novo_codigo();
    s_quer = num_ler("ctl", 0) > 0;
    s_vl = esp_random() & 0xffff;   // depois de reiniciar, o telefone não confunde esta lista com a que tinha
}

void controle_passo(void)
{
    if (s_h && !s_quer) { httpd_stop(s_h); s_h = NULL; ESP_LOGI(TAG, "desligado"); }
    if (!s_quer) return;
    radio_t e;
    radio_estado(&e);
    if (!s_lista || e.versao_lista != s_vr || fav_versao() != s_vf) {
        s_vr = e.versao_lista;
        s_vf = fav_versao();
        refazer(lista_total());
    }
    if (!s_h && g_wifi) {
        static int espera;
        if (espera) espera--;
        else { comecar(); if (!s_h) espera = 100; }   // sem memória agora: tenta daqui a 10 s
    }
    ped_t p;
    while (xQueueReceive(s_fila, &p, 0) == pdTRUE) fazer(&p);
}
