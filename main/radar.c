// GuardBox - SpeedGuard na placa.
// Base de radares e parks: a mesma do app SpeedGuard (ramo "data" do
// repositório, pedaços de 2° x 2°). Lê do cartão SD (/sdcard/sg/radars e
// /sdcard/sg/parks); sem cartão usa a base da Europa incluída no programa
// (base.bin); fora dessa zona descarrega com Wi-Fi e guarda no cartão.
// Comunidade: os mesmos radares, avisos e parks do Firebase do SpeedGuard.
#include "radar.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "clima.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"

#include "audio.h"
#include "base.h"
#include "config.h"
#include "gps.h"
#include "net.h"
#include "sdcard.h"
#include "wifi.h"

static const char *TAG = "radar";

#define URL_DADOS "https://raw.githubusercontent.com/tecsattv-gif/SpeedGuard/data"
#define FB_BASE "https://firestore.googleapis.com/v1/projects/speedguard001/databases/(default)/documents"
#define FB_KEY "AIzaSyCOr4JdcCHIL1I7XEZgmw-QSQE7yVimfQg"

#define MAX_TILES 6
#define MAX_RAD 12000
#define MAX_PARK 6000
#define MAX_COM 600
#define MAX_PEND 24

const char *const radar_tipo_txt[RT_N] = {
    "Radar fixo", "Radar móvel", "Velocidade média", "Semáforo",
    "Polícia", "Acidente", "Fila", "Obra", "Perigo",
};
static const char *const tipo_voz[RT_N] = {
    "radar_fixo", "radar_movel", "velocidade_media", "semaforo",
    "policia", "acidente", "fila", "obra", "perigo",
};
static const char *const tipo_fb[RT_N] = {
    "comunidade", "movel", "comunidade", "comunidade",
    "policia", "acidente", "fila", "obra", "perigo",
};

typedef struct {
    float lat, lon;
    int16_t td;        // sentido do trânsito vigiado (graus, -1 = desconhecido)
    int16_t rb;        // rumo da via (graus, -1 = desconhecido)
    uint8_t mao_unica;
    uint8_t tipo;
    uint8_t limite;
    uint8_t com;       // da comunidade
    int64_t check;     // radar móvel: confirmar depois disto (ms UTC)
    char id[24];       // id do documento no Firebase (comunidade)
} rad_t;

typedef struct {
    float lat, lon;
    int16_t rb;
    uint8_t mao_unica, flags;
    char nome[40];
} park_t;

// base carregada (protegida por s_mx)
static rad_t *s_rad;      static int s_nrad;     // dos pedaços + comunidade
static park_t *s_park;    static int s_npark;
static char s_tiles[MAX_TILES][16]; static int s_ntiles;
static int s_ncom, s_navisos;
static SemaphoreHandle_t s_mx;
static char s_origem[48] = "A carregar…";
static volatile int s_net_st;   // última resposta da internet (0 = ainda nada, -1 = sem resposta)

extern const uint8_t base_ini[] asm("_binary_base_bin_start");
extern const uint8_t base_fim[] asm("_binary_base_bin_end");

// alerta atual
static radar_alerta_t s_alerta;
static char s_alerta_id[24];
static int s_estagio;          // último estágio falado (índice em ESTAGIOS)
static float s_alerta_lat, s_alerta_lon;
static int64_t s_passou_ate;   // não repetir o mesmo radar logo a seguir
static float s_passou_lat, s_passou_lon;

// pergunta "ainda está lá?"
static bool s_pergunta;
static char s_pergunta_id[24];
static int64_t s_pergunta_ate;

// reportes à espera de Wi-Fi (JSON do documento Firebase)
typedef struct { char metodo[8]; char caminho[64]; char corpo[360]; } pend_t;
static pend_t s_pend[MAX_PEND];
static int s_npend;

// posição para a tarefa de rede
static volatile double s_lat, s_lon;
static volatile bool s_tem_pos;

static const int ESTAGIOS[] = {1000, 800, 500, 400, 300, 100};
#define N_ESTAGIOS 6

// ------------------------------------------------------------------ util
static float ang_dif(float a, float b)
{
    float d = fabsf(fmodf(a - b, 360.0f));
    return d > 180 ? 360 - d : d;
}

static int64_t agora_ms(void)
{
    gps_data_t g;
    gps_get(&g);
    static int64_t base = 0, base_us = 0;
    int64_t u = gps_utc(&g);
    if (u > 0) { base = u * 1000; base_us = esp_timer_get_time(); return base; }
    if (base) return base + (esp_timer_get_time() - base_us) / 1000;
    return 0;
}

static void chave(double lat, double lon, char *k, size_t n)
{
    snprintf(k, n, "%d_%d", (int)(floor(lat / 2) * 2), (int)(floor(lon / 2) * 2));
}

static void guardar_pend(void)
{
    nvs_handle_t h;
    if (nvs_open("radar", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "pend", s_pend, sizeof(pend_t) * s_npend);
    nvs_commit(h);
    nvs_close(h);
}

static void carregar_pend(void)
{
    nvs_handle_t h;
    if (nvs_open("radar", NVS_READONLY, &h) != ESP_OK) return;
    size_t n = sizeof s_pend;
    if (nvs_get_blob(h, "pend", s_pend, &n) == ESP_OK) s_npend = n / sizeof(pend_t);
    nvs_close(h);
}

static void juntar_pend(const char *metodo, const char *caminho, const char *corpo)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (s_npend == MAX_PEND) {
        memmove(&s_pend[0], &s_pend[1], sizeof(pend_t) * (MAX_PEND - 1));
        s_npend--;
    }
    pend_t *p = &s_pend[s_npend++];
    memset(p, 0, sizeof *p);
    strncpy(p->metodo, metodo, sizeof p->metodo - 1);
    strncpy(p->caminho, caminho, sizeof p->caminho - 1);
    if (corpo) strncpy(p->corpo, corpo, sizeof p->corpo - 1);
    guardar_pend();
    xSemaphoreGive(s_mx);
}

// ------------------------------------------------------------------ leitura dos pedaços
static char *ler_arquivo(const char *cam, size_t *n)
{
    FILE *f = fopen(cam, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long t = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (t < 0 || t > 16 * 1024 * 1024) { fclose(f); return NULL; }
    char *b = heap_caps_malloc(t + 1, MALLOC_CAP_SPIRAM);
    if (!b) { fclose(f); return NULL; }
    size_t r = fread(b, 1, t, f);
    fclose(f);
    b[r] = 0;
    if (n) *n = r;
    return b;
}

static bool escrever_arquivo(const char *cam, const char *b, size_t n)
{
    FILE *f = fopen(cam, "wb");
    if (!f) return false;
    bool ok = fwrite(b, 1, n, f) == n;
    fclose(f);
    return ok;
}

static char *ler_pedaco_sd(const char *tipo, const char *k)
{
    if (!sdcard_montado()) return NULL;
    char cam[80];
    snprintf(cam, sizeof cam, SDCARD_RAIZ "/sg/%s/%s.json", tipo, k);
    return ler_arquivo(cam, NULL);
}

// descarrega um pedaço (Wi-Fi) e guarda-o no cartão. *ok = houve resposta
// válida, mesmo que o pedaço não tenha dados (mar, etc.: 404)
static char *descarregar_pedaco(const char *tipo, const char *k, bool *ok)
{
    *ok = false;
    if (wifi_estado() != WIFI_LIGADO) return NULL;
    char cam[80];
    snprintf(cam, sizeof cam, SDCARD_RAIZ "/sg/%s/%s.json", tipo, k);
    char *b = NULL;
    char url[128];
    snprintf(url, sizeof url, URL_DADOS "/%s/%s.json", tipo, k);
    size_t n = 0;
    int st = net_http("GET", url, NULL, &b, &n, 8 * 1024 * 1024);
    s_net_st = st;
    if (st == 404) {   // pedaço sem dados (mar, etc.): guarda vazio para não pedir outra vez
        free(b);
        if (sdcard_montado()) escrever_arquivo(cam, "[]", 2);
        *ok = true;
        return NULL;
    }
    if (st != 200 || !b) { free(b); return NULL; }
    *ok = true;
    if (sdcard_montado()) escrever_arquivo(cam, b, n);
    ESP_LOGI(TAG, "descarregado %s/%s (%u bytes)", tipo, k, (unsigned)n);
    return b;
}

static int num(cJSON *o, const char *k, int def)
{
    cJSON *v = cJSON_GetObjectItem(o, k);
    if (cJSON_IsNumber(v)) return v->valueint;
    if (cJSON_IsString(v)) return atoi(v->valuestring);
    return def;
}

static const char *str(cJSON *o, const char *k)
{
    cJSON *v = cJSON_GetObjectItem(o, k);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}

// via mais perto (rd[0]): rumo e mão única
static void via(cJSON *o, int16_t *rb, uint8_t *mu)
{
    *rb = -1;
    *mu = 0;
    cJSON *rd = cJSON_GetObjectItem(o, "rd");
    cJSON *r0 = cJSON_IsArray(rd) ? cJSON_GetArrayItem(rd, 0) : NULL;
    if (!r0) return;
    cJSON *d = cJSON_GetObjectItem(r0, "d");
    if (cJSON_IsNumber(d) && d->valuedouble > 40) return;
    *rb = num(r0, "b", -1);
    *mu = num(r0, "o", 0) ? 1 : 0;
}

static int juntar_radares(const char *json, rad_t *out, int n, int max)
{
    cJSON *a = cJSON_Parse(json);
    if (!cJSON_IsArray(a)) { cJSON_Delete(a); return n; }
    cJSON *o;
    cJSON_ArrayForEach(o, a) {
        if (n >= max) break;
        cJSON *t = cJSON_GetObjectItem(o, "tags");
        const char *enf = t ? str(t, "enforcement") : NULL;
        const char *sec = t ? str(t, "section") : NULL;
        if (sec && !strcmp(sec, "end")) continue;   // fim do troço de velocidade média
        rad_t *r = &out[n];
        memset(r, 0, sizeof *r);
        cJSON *la = cJSON_GetObjectItem(o, "lat"), *lo = cJSON_GetObjectItem(o, "lon");
        if (!cJSON_IsNumber(la) || !cJSON_IsNumber(lo)) continue;
        r->lat = la->valuedouble;
        r->lon = lo->valuedouble;
        r->tipo = RT_FIXO;
        if (enf && !strcmp(enf, "traffic_signals")) r->tipo = RT_SEMAFORO;
        else if (enf && !strcmp(enf, "average_speed")) r->tipo = RT_MEDIA;
        int lim = t ? num(t, "maxspeed", 0) : 0;
        r->limite = (lim > 0 && lim < 200) ? lim : 0;
        r->td = num(o, "td", -1);
        via(o, &r->rb, &r->mao_unica);
        n++;
    }
    cJSON_Delete(a);
    return n;
}

static int juntar_parks(const char *json, park_t *out, int n, int max)
{
    cJSON *a = cJSON_Parse(json);
    if (!cJSON_IsArray(a)) { cJSON_Delete(a); return n; }
    cJSON *o;
    cJSON_ArrayForEach(o, a) {
        if (n >= max) break;
        cJSON *la = cJSON_GetObjectItem(o, "a"), *lo = cJSON_GetObjectItem(o, "o");
        if (!cJSON_IsNumber(la) || !cJSON_IsNumber(lo)) continue;
        park_t *p = &out[n];
        memset(p, 0, sizeof *p);
        p->lat = la->valuedouble;
        p->lon = lo->valuedouble;
        via(o, &p->rb, &p->mao_unica);
        cJSON *t = cJSON_GetObjectItem(o, "t");
        const char *nome = t ? str(t, "name") : NULL;
        const char *hw = t ? str(t, "highway") : NULL;
        snprintf(p->nome, sizeof p->nome, "%s", nome && nome[0] ? nome :
                 (hw && !strcmp(hw, "services")) ? "Área de serviço" :
                 (hw && !strcmp(hw, "rest_area")) ? "Área de descanso" : "Park de camiões");
        if (t) {
            const char *v;
            if ((v = str(t, "toilets")) && strcmp(v, "no")) p->flags |= PK_WC;
            if ((v = str(t, "shower")) && strcmp(v, "no")) p->flags |= PK_DUCHE;
            if ((v = str(t, "fuel")) && strcmp(v, "no")) p->flags |= PK_COMBUST;
            if (hw && !strcmp(hw, "services")) p->flags |= PK_COMBUST;
            if ((v = str(t, "restaurant")) && strcmp(v, "no")) p->flags |= PK_RESTAUR;
            if ((v = str(t, "food")) && strcmp(v, "no")) p->flags |= PK_RESTAUR;
            if ((v = str(t, "fee")) && !strcmp(v, "yes")) p->flags |= PK_SEGURO;
        }
        n++;
    }
    cJSON_Delete(a);
    return n;
}

// pedaços da base incluída no programa
static int juntar_radares_base(int la, int lo, rad_t *out, int n, int max)
{
    int k;
    const base_rad_t *b = base_radares(la, lo, &k);
    for (int i = 0; i < k && n < max; i++, n++) {
        rad_t *r = &out[n];
        memset(r, 0, sizeof *r);
        r->lat = b[i].lat / 1e6;
        r->lon = b[i].lon / 1e6;
        r->td = b[i].td;
        r->rb = b[i].rb;
        r->mao_unica = b[i].mao_unica;
        r->tipo = b[i].tipo;
        r->limite = b[i].limite;
    }
    return n;
}

static int juntar_parks_base(int la, int lo, park_t *out, int n, int max)
{
    int k;
    const base_park_t *b = base_parks(la, lo, &k);
    for (int i = 0; i < k && n < max; i++, n++) {
        park_t *p = &out[n];
        memset(p, 0, sizeof *p);
        p->lat = b[i].lat / 1e6;
        p->lon = b[i].lon / 1e6;
        p->rb = b[i].rb;
        p->mao_unica = b[i].mao_unica;
        p->flags = b[i].flags;
        snprintf(p->nome, sizeof p->nome, "%s", base_nome(&b[i]));
    }
    return n;
}

// os meus parks (guardados no cartão e na NVS): uma linha "lat;lon;rumo;flags;nome"
static int juntar_meus_parks(park_t *out, int n, int max)
{
    char *b = sdcard_montado() ? ler_arquivo(SDCARD_RAIZ "/gb/meus_parks.txt", NULL) : NULL;
    if (!b) return n;
    char *linha = strtok(b, "\n");
    while (linha && n < max) {
        park_t *p = &out[n];
        memset(p, 0, sizeof *p);
        float la, lo;
        int rb, fl;
        char nome[40] = "";
        if (sscanf(linha, "%f;%f;%d;%d;%39[^\n]", &la, &lo, &rb, &fl, nome) >= 4) {
            p->lat = la; p->lon = lo; p->rb = rb; p->mao_unica = rb >= 0; p->flags = fl | PK_MEU;
            snprintf(p->nome, sizeof p->nome, "%s", nome[0] ? nome : "O meu park");
            n++;
        }
        linha = strtok(NULL, "\n");
    }
    free(b);
    return n;
}

// ------------------------------------------------------------------ comunidade (Firebase)
static double fb_num(cJSON *f, const char *k, double def)
{
    cJSON *o = cJSON_GetObjectItem(f, k);
    if (!o) return def;
    cJSON *v = cJSON_GetObjectItem(o, "doubleValue");
    if (cJSON_IsNumber(v)) return v->valuedouble;
    v = cJSON_GetObjectItem(o, "integerValue");
    if (cJSON_IsString(v)) return atof(v->valuestring);
    if (cJSON_IsNumber(v)) return v->valuedouble;
    return def;
}

static const char *fb_str(cJSON *f, const char *k)
{
    cJSON *o = cJSON_GetObjectItem(f, k);
    cJSON *v = o ? cJSON_GetObjectItem(o, "stringValue") : NULL;
    return cJSON_IsString(v) ? v->valuestring : NULL;
}

static rad_t s_com[MAX_COM];
static int s_ncom_tmp;
static park_t s_park_com[300];
static int s_npark_com;

static void buscar_comunidade(double lat, double lon)
{
    int la = (int)floor(lat * 10), lo = (int)floor(lon * 10);
    char corpo[1100];
    int p = snprintf(corpo, sizeof corpo,
                     "{\"structuredQuery\":{\"from\":[{\"collectionId\":\"radars\"}],\"where\":{\"fieldFilter\":"
                     "{\"field\":{\"fieldPath\":\"cell\"},\"op\":\"IN\",\"value\":{\"arrayValue\":{\"values\":[");
    bool primeiro = true;
    for (int i = -1; i <= 1; i++)
        for (int j = -1; j <= 1; j++)
            p += snprintf(corpo + p, sizeof corpo - p, "%s{\"stringValue\":\"%d_%d\"}", primeiro ? "" : ",", la + i, lo + j), primeiro = false;
    snprintf(corpo + p, sizeof corpo - p, "]}}}},\"limit\":%d}}", MAX_COM);
    char *r = NULL;
    int st = net_http("POST", FB_BASE ":runQuery?key=" FB_KEY, corpo, &r, NULL, 2 * 1024 * 1024);
    s_net_st = st;
    if (st != 200 || !r) { free(r); return; }
    cJSON *a = cJSON_Parse(r);
    free(r);
    if (!cJSON_IsArray(a)) { cJSON_Delete(a); return; }
    int64_t agora = agora_ms();
    int n = 0;
    cJSON *it;
    cJSON_ArrayForEach(it, a) {
        cJSON *doc = cJSON_GetObjectItem(it, "document");
        cJSON *f = doc ? cJSON_GetObjectItem(doc, "fields") : NULL;
        if (!f || n >= MAX_COM) continue;
        const char *tipo = fb_str(f, "type");
        if (!tipo) continue;
        int t = -1;
        if (!strcmp(tipo, "movel")) t = RT_MOVEL;
        else if (!strcmp(tipo, "comunidade")) t = RT_FIXO;
        else for (int k = RT_POLICIA; k < RT_N; k++) if (!strcmp(tipo, tipo_fb[k])) t = k;
        if (t < 0) continue;
        int64_t check = (int64_t)fb_num(f, "checkAfter", 0);
        if (RT_E_AVISO(t) && check > 0 && agora > 0 && check < agora) continue;   // aviso já expirou (6 h)
        rad_t *x = &s_com[n];
        memset(x, 0, sizeof *x);
        x->lat = fb_num(f, "lat", 0);
        x->lon = fb_num(f, "lon", 0);
        x->tipo = t;
        x->limite = (uint8_t)fb_num(f, "maxSpeed", 0);
        x->td = (int16_t)fb_num(f, "direction", -1);
        x->rb = -1;
        x->com = 1;
        x->check = check;
        const char *nome = cJSON_GetStringValue(cJSON_GetObjectItem(doc, "name"));
        if (nome) {
            const char *u = strrchr(nome, '/');
            snprintf(x->id, sizeof x->id, "%s", u ? u + 1 : nome);
        }
        n++;
    }
    cJSON_Delete(a);
    s_ncom_tmp = n;
    ESP_LOGI(TAG, "comunidade: %d radares/avisos perto", n);
}

static void buscar_parks_comunidade(void)
{
    const char *corpo =
        "{\"structuredQuery\":{\"from\":[{\"collectionId\":\"radars\"}],\"where\":{\"fieldFilter\":"
        "{\"field\":{\"fieldPath\":\"type\"},\"op\":\"IN\",\"value\":{\"arrayValue\":{\"values\":["
        "{\"stringValue\":\"park_privado\"},{\"stringValue\":\"park_free\"},{\"stringValue\":\"park_zona\"}]}}}},\"limit\":5000}}";
    char *r = NULL;
    int st = net_http("POST", FB_BASE ":runQuery?key=" FB_KEY, corpo, &r, NULL, 4 * 1024 * 1024);
    s_net_st = st;
    if (st != 200 || !r) { free(r); return; }
    cJSON *a = cJSON_Parse(r);
    free(r);
    if (!cJSON_IsArray(a)) { cJSON_Delete(a); return; }
    int64_t agora = agora_ms();
    int n = 0;
    cJSON *it;
    cJSON_ArrayForEach(it, a) {
        cJSON *doc = cJSON_GetObjectItem(it, "document");
        cJSON *f = doc ? cJSON_GetObjectItem(doc, "fields") : NULL;
        if (!f || n >= 300) continue;
        int64_t check = (int64_t)fb_num(f, "checkAfter", 0);
        if (check > 0 && agora > 0 && check < agora) continue;
        park_t *p = &s_park_com[n];
        memset(p, 0, sizeof *p);
        p->lat = fb_num(f, "lat", 0);
        p->lon = fb_num(f, "lon", 0);
        p->rb = (int16_t)fb_num(f, "direction", -1);
        p->mao_unica = p->rb >= 0;
        p->flags = PK_COMUNID;
        const char *cell = fb_str(f, "cell");
        snprintf(p->nome, sizeof p->nome, "%s", cell && !strncmp(cell, "p|", 2) && cell[2] ? cell + 2 : "Park (motoristas)");
        n++;
    }
    cJSON_Delete(a);
    s_npark_com = n;
    ESP_LOGI(TAG, "comunidade: %d parks", n);
}

static void enviar_pendentes(void)
{
    while (true) {
        xSemaphoreTake(s_mx, portMAX_DELAY);
        if (s_npend == 0) { xSemaphoreGive(s_mx); return; }
        pend_t p = s_pend[0];
        xSemaphoreGive(s_mx);
        char url[200];
        snprintf(url, sizeof url, FB_BASE "/%s%skey=" FB_KEY, p.caminho, strchr(p.caminho, '?') ? "&" : "?");
        int st = net_http(p.metodo, url, p.corpo[0] ? p.corpo : NULL, NULL, NULL, 0);
        if (st < 0) return;   // sem rede: tenta depois
        ESP_LOGI(TAG, "reporte enviado (%s %s): %d", p.metodo, p.caminho, st);
        xSemaphoreTake(s_mx, portMAX_DELAY);
        memmove(&s_pend[0], &s_pend[1], sizeof(pend_t) * (s_npend - 1));
        s_npend--;
        guardar_pend();
        xSemaphoreGive(s_mx);
    }
}

// ------------------------------------------------------------------ carga da base
static bool tile_carregado(const char *k)
{
    for (int i = 0; i < s_ntiles; i++) if (!strcmp(s_tiles[i], k)) return true;
    return false;
}

// pedaços precisos: o da posição e os vizinhos a menos de ~25 km da borda
static int tiles_precisos(double lat, double lon, char out[][16])
{
    int n = 0;
    for (int i = -1; i <= 1; i++)
        for (int j = -1; j <= 1; j++) {
            double la = lat + i * 0.25, lo = lon + j * 0.35;
            char k[16];
            chave(la, lo, k, sizeof k);
            bool rep = false;
            for (int x = 0; x < n; x++) if (!strcmp(out[x], k)) rep = true;
            if (!rep && n < MAX_TILES) strcpy(out[n++], k);
        }
    return n;
}

static bool s_sd_visto;        // o cartão já estava montado na última carga
static int64_t s_tentar_em;    // depois de falhar: só volta a tentar a esta hora

static void recarregar(double lat, double lon)
{
    char quero[MAX_TILES][16];
    int nq = tiles_precisos(lat, lon, quero);
    bool sd = sdcard_montado();
    bool igual = nq == s_ntiles && sd == s_sd_visto;
    for (int i = 0; i < nq && igual; i++) if (!tile_carregado(quero[i])) igual = false;
    if (igual) return;
    if (sd == s_sd_visto && esp_timer_get_time() < s_tentar_em) return;

    rad_t *nr = heap_caps_malloc(sizeof(rad_t) * MAX_RAD, MALLOC_CAP_SPIRAM);
    park_t *np = heap_caps_malloc(sizeof(park_t) * MAX_PARK, MALLOC_CAP_SPIRAM);
    if (!nr || !np) { free(nr); free(np); return; }
    const int max_r = MAX_RAD - MAX_COM, max_p = MAX_PARK - 400;
    int nrad = 0, npark = 0, ok = 0, do_sd = 0, da_base = 0;
    for (int i = 0; i < nq; i++) {
        int la = 0, lo = 0;
        sscanf(quero[i], "%d_%d", &la, &lo);
        bool incluido = base_cobre(la, lo), ok_r = true, ok_p = true;
        char *b = ler_pedaco_sd("radars", quero[i]);
        if (b) do_sd++;
        else if (incluido) { nrad = juntar_radares_base(la, lo, nr, nrad, max_r); da_base++; }
        else b = descarregar_pedaco("radars", quero[i], &ok_r);
        if (b) { nrad = juntar_radares(b, nr, nrad, max_r); free(b); }
        b = ler_pedaco_sd("parks", quero[i]);
        if (!b) {
            if (incluido) npark = juntar_parks_base(la, lo, np, npark, max_p);
            else b = descarregar_pedaco("parks", quero[i], &ok_p);
        }
        if (b) { npark = juntar_parks(b, np, npark, max_p); free(b); }
        if (ok_r && ok_p) ok++;
    }
    s_sd_visto = sd;
    s_tentar_em = ok == nq ? 0 : esp_timer_get_time() + (s_net_st ? 60 : 10) * 1000000LL;
    if (ok == 0 && s_rad && s_nrad > 0) {   // nada de novo: fica com a base que já tinha
        free(nr);
        free(np);
        ESP_LOGW(TAG, "base: sem resposta (%d), fica a anterior", s_net_st);
        return;
    }
    npark = juntar_meus_parks(np, npark, MAX_PARK - 300);

    xSemaphoreTake(s_mx, portMAX_DELAY);
    free(s_rad);
    free(s_park);
    s_rad = nr;
    s_nrad = nrad;
    s_park = np;
    s_npark = npark;
    s_ncom = 0;
    s_navisos = 0;
    // os pedaços que não se conseguiram ler ficam por carregar (tenta outra vez)
    s_ntiles = 0;
    if (ok == nq) {
        for (int i = 0; i < nq; i++) strcpy(s_tiles[s_ntiles++], quero[i]);
    }
    uint32_t d = base_data();
    if (ok == 0) snprintf(s_origem, sizeof s_origem, "Sem base nesta zona: precisa de Wi-Fi");
    else if (da_base) snprintf(s_origem, sizeof s_origem, "Base da Europa de %02u/%02u/%02u",
                               (unsigned)(d % 100), (unsigned)(d / 100 % 100), (unsigned)(d / 10000 % 100));
    else snprintf(s_origem, sizeof s_origem, do_sd ? "Base no cartão SD" : "Base online (sem cartão SD)");
    xSemaphoreGive(s_mx);
    ESP_LOGI(TAG, "base: %d radares, %d parks (%d/%d pedacos)", nrad, npark, ok, nq);
}

// junta os radares da comunidade ao fim da lista
static void aplicar_comunidade(void)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (s_rad) {
        int base = s_nrad - s_ncom;
        int n = s_ncom_tmp;
        if (base + n > MAX_RAD) n = MAX_RAD - base;
        memcpy(&s_rad[base], s_com, sizeof(rad_t) * n);
        s_nrad = base + n;
        s_ncom = n;
        s_navisos = 0;
        for (int i = 0; i < n; i++) if (RT_E_AVISO(s_com[i].tipo)) s_navisos++;
    }
    if (s_park && s_npark_com > 0) {
        // tira os parks da comunidade antigos e junta os novos
        int w = 0;
        for (int i = 0; i < s_npark; i++) if (!(s_park[i].flags & PK_COMUNID)) s_park[w++] = s_park[i];
        for (int i = 0; i < s_npark_com && w < MAX_PARK; i++) s_park[w++] = s_park_com[i];
        s_npark = w;
    }
    xSemaphoreGive(s_mx);
}

static void tarefa_rede(void *arg)
{
    (void)arg;
    int64_t ult_com = 0, ult_parks = 0, ult_base = 0;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(5000));
        if (!s_tem_pos) continue;
        double lat = s_lat, lon = s_lon;
        int64_t us = esp_timer_get_time();
        bool wifi = wifi_estado() == WIFI_LIGADO;
        if (us - ult_base > 10000000LL) {
            ult_base = us;
            recarregar(lat, lon);
            aplicar_comunidade();
        }
        if (wifi && g_cfg.comunidade) {
            enviar_pendentes();
            if (us - ult_com > 120000000LL || ult_com == 0) {
                ult_com = us;
                buscar_comunidade(lat, lon);
                aplicar_comunidade();
            }
            if (us - ult_parks > 3600000000LL || ult_parks == 0) {
                ult_parks = us;
                buscar_parks_comunidade();
                aplicar_comunidade();
            }
        }
        clima_passo();
    }
}

// ------------------------------------------------------------------ avisos
// o ponto (plat, plon) está à frente, na mesma via e no mesmo sentido?
static bool a_frente(double lat, double lon, float rumo, float plat, float plon,
                     int td, int rb, int mu, float *dist, float folga)
{
    float d = gps_distance_m(lat, lon, plat, plon);
    float b = gps_rumo(lat, lon, plat, plon);
    float delta = ang_dif(rumo, b);
    if (delta > 75) return false;
    float lateral = d * sinf(delta * (float)M_PI / 180.0f);
    if (lateral > folga + d * 0.12f) return false;
    if (td >= 0) {
        if (ang_dif(rumo, td) > 50) return false;          // vigia o outro sentido
    } else if (rb >= 0) {
        float dv = ang_dif(rumo, rb);
        if (mu) { if (dv > 50) return false; }              // via de mão única ao contrário
        else if (dv > 50 && dv < 130) return false;         // via que cruza
    }
    *dist = d;
    return true;
}

static void falar_alerta(const rad_t *r, int estagio, bool primeiro)
{
    char lim[16] = "", met[24];
    snprintf(met, sizeof met, "a_%d_metros", ESTAGIOS[estagio]);
    if (primeiro && r->limite >= 30 && r->limite <= 130 && r->limite % 10 == 0) snprintf(lim, sizeof lim, "limite_%d", r->limite);
    if (RT_E_AVISO(r->tipo)) {
        if (primeiro) audio_falar1(tipo_voz[r->tipo]);
        return;
    }
    const char *p[3] = {primeiro ? tipo_voz[r->tipo] : NULL, met, lim[0] ? lim : NULL};
    audio_falar(p, 3);
}

static void verificar_alertas(void)
{
    gps_data_t g;
    gps_get(&g);
    int64_t us = esp_timer_get_time();
    bool ok = g.valid && (us - g.last_update_us) < 3000000;
    if (ok) {
        s_lat = g.lat;
        s_lon = g.lon;
        s_tem_pos = true;
    }
    if (!ok || g.speed_kmh < 12) {
        // parado ou sem GPS: mantém o alerta só se já estava muito perto
        if (!ok) s_alerta.ativo = false;
        return;
    }
    float rumo = g.course_deg;
    const rad_t *melhor = NULL;
    float md = 1101;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    for (int i = 0; i < s_nrad; i++) {
        const rad_t *r = &s_rad[i];
        if (fabs(r->lat - g.lat) > 0.015f || fabs(r->lon - g.lon) > 0.025f) continue;
        float d;
        if (!a_frente(g.lat, g.lon, rumo, r->lat, r->lon, r->td, r->rb, r->mao_unica, &d, 30)) continue;
        if (s_passou_ate > us && gps_distance_m(r->lat, r->lon, s_passou_lat, s_passou_lon) < 5) continue;
        if (d < md) { md = d; melhor = r; }
    }
    rad_t r;
    bool tem = melhor != NULL;
    if (tem) r = *melhor;
    xSemaphoreGive(s_mx);

    if (!tem) {
        if (s_alerta.ativo) {
            // passou o radar (já não está à frente)
            float d = gps_distance_m(g.lat, g.lon, s_alerta_lat, s_alerta_lon);
            if (d < 300) {
                s_passou_ate = us + 120000000LL;
                s_passou_lat = s_alerta_lat;
                s_passou_lon = s_alerta_lon;
            }
            // radar móvel com mais de 48 h: pergunta se ainda lá está
            if (s_alerta.tipo == RT_MOVEL && s_alerta.comunidade && s_alerta_id[0] && !s_pergunta) {
                int64_t agora = agora_ms();
                xSemaphoreTake(s_mx, portMAX_DELAY);
                for (int i = 0; i < s_nrad; i++)
                    if (!strcmp(s_rad[i].id, s_alerta_id) && s_rad[i].check > 0 && agora > s_rad[i].check) {
                        s_pergunta = true;
                        strcpy(s_pergunta_id, s_alerta_id);
                        s_pergunta_ate = us + 25000000LL;
                    }
                xSemaphoreGive(s_mx);
                if (s_pergunta) audio_falar1("radar_ainda_la");
            }
        }
        s_alerta.ativo = false;
        s_alerta_id[0] = 0;
        return;
    }

    bool novo = !s_alerta.ativo || fabsf(r.lat - s_alerta_lat) > 1e-6f || fabsf(r.lon - s_alerta_lon) > 1e-6f;
    if (novo) {
        s_estagio = -1;
        s_alerta_lat = r.lat;
        s_alerta_lon = r.lon;
        strcpy(s_alerta_id, r.id);
    }
    // estágio atual: o menor limiar acima da distância
    int est = -1;
    for (int i = 0; i < N_ESTAGIOS; i++) if (md <= ESTAGIOS[i]) est = i;
    if (est > s_estagio) {
        falar_alerta(&r, est, s_estagio < 0);
        s_estagio = est;
    }
    s_alerta.ativo = true;
    s_alerta.tipo = r.tipo;
    s_alerta.dist = (int)md;
    s_alerta.limite = r.limite;
    s_alerta.comunidade = r.com;
}

static void tarefa_alertas(void *arg)
{
    (void)arg;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(500));
        verificar_alertas();
        if (s_pergunta && esp_timer_get_time() > s_pergunta_ate) s_pergunta = false;   // sem resposta: continua ativo
    }
}

// ------------------------------------------------------------------ API
// JSON na PSRAM: em pedaços pequenos gastava a memória interna toda e deixava
// o Wi-Fi e as ligações seguras sem espaço
static void *json_malloc(size_t n)
{
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
    return p ? p : malloc(n);
}

void radar_iniciar(void)
{
    cJSON_Hooks h = {.malloc_fn = json_malloc, .free_fn = free};
    cJSON_InitHooks(&h);
    size_t nb = base_fim - base_ini;
    const uint8_t *pb = base_ini;
    if ((uintptr_t)pb & 3) {   // o compilador não garante o alinhamento dos ficheiros incluídos
        uint8_t *c = heap_caps_aligned_alloc(4, nb, MALLOC_CAP_SPIRAM);
        if (c) memcpy(c, pb, nb);
        pb = c;
    }
    if (!base_abrir(pb, nb)) ESP_LOGE(TAG, "base incluida vazia ou estragada");
    s_mx = xSemaphoreCreateMutex();
    carregar_pend();
    xTaskCreate(tarefa_alertas, "radar", 6144, NULL, 5, NULL);
    xTaskCreate(tarefa_rede, "radar_net", 16384, NULL, 3, NULL);
}

void radar_alerta(radar_alerta_t *out) { *out = s_alerta; }

typedef struct { float d; int i; } ord_t;
static int cmp_ord(const void *a, const void *b)
{
    float x = ((const ord_t *)a)->d, y = ((const ord_t *)b)->d;
    return x < y ? -1 : x > y;
}

#define PARKS_KMH 12   // a partir daqui o rumo do GPS é de confiança

bool radar_parks_a_frente(void)
{
    gps_data_t g;
    gps_get(&g);
    return g.valid && g.speed_kmh >= PARKS_KMH;
}

int radar_parks(park_frente_t *out, int max)
{
    gps_data_t g;
    gps_get(&g);
    if (!g.valid) return 0;
    bool anda = g.speed_kmh >= PARKS_KMH;
    static ord_t ord[400];
    int n = 0;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    for (int i = 0; i < s_npark && n < 400; i++) {
        const park_t *p = &s_park[i];
        if (fabs(p->lat - g.lat) > 1.0f || fabs(p->lon - g.lon) > 1.5f) continue;
        float d;
        if (anda) {
            if (!a_frente(g.lat, g.lon, g.course_deg, p->lat, p->lon, -1, p->rb, p->mao_unica, &d, 800)) continue;
        } else {
            d = gps_distance_m(g.lat, g.lon, p->lat, p->lon);
        }
        ord[n].d = d;
        ord[n].i = i;
        n++;
    }
    qsort(ord, n, sizeof(ord_t), cmp_ord);
    int k = n < max ? n : max;
    for (int j = 0; j < k; j++) {
        const park_t *p = &s_park[ord[j].i];
        snprintf(out[j].nome, sizeof out[j].nome, "%s", p->nome);
        out[j].dist_km = ord[j].d / 1000.0f;
        out[j].flags = p->flags;
        out[j].lat = p->lat;
        out[j].lon = p->lon;
    }
    xSemaphoreGive(s_mx);
    return k;
}

void radar_base(radar_base_t *o)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    o->radares = s_nrad - s_navisos;
    o->avisos = s_navisos;
    o->parks = s_npark;
    o->tiles = s_ntiles;
    o->sd = sdcard_montado();
    o->pendentes = s_npend;
    o->net = s_net_st;
    snprintf(o->origem, sizeof o->origem, "%s", s_origem);
    xSemaphoreGive(s_mx);
}

bool radar_reportar(radar_tipo_t tipo, int limite)
{
    gps_data_t g;
    gps_get(&g);
    if (!g.valid || tipo >= RT_N) return false;
    int64_t agora = agora_ms();
    if (agora == 0) return false;
    int64_t check = RT_E_AVISO(tipo) ? agora + 6LL * 3600 * 1000 : tipo == RT_MOVEL ? agora + 48LL * 3600 * 1000 : 0;
    float dir = g.speed_kmh >= 8 ? g.course_deg : -1;
    char corpo[360];
    int p = snprintf(corpo, sizeof corpo,
                     "{\"fields\":{\"lat\":{\"doubleValue\":%.6f},\"lon\":{\"doubleValue\":%.6f},"
                     "\"cell\":{\"stringValue\":\"%d_%d\"},\"type\":{\"stringValue\":\"%s\"},"
                     "\"createdAt\":{\"integerValue\":\"%lld\"},\"checkAfter\":{\"integerValue\":\"%lld\"}",
                     g.lat, g.lon, (int)floor(g.lat * 10), (int)floor(g.lon * 10), tipo_fb[tipo],
                     (long long)agora, (long long)check);
    if (limite > 0 && !RT_E_AVISO(tipo)) p += snprintf(corpo + p, sizeof corpo - p, ",\"maxSpeed\":{\"integerValue\":\"%d\"}", limite);
    if (dir >= 0) p += snprintf(corpo + p, sizeof corpo - p, ",\"direction\":{\"doubleValue\":%.1f}", dir);
    snprintf(corpo + p, sizeof corpo - p, "}}");

    // aparece logo na placa (sem esperar pelo Firebase)
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (s_rad && s_nrad < MAX_RAD) {
        rad_t *r = &s_rad[s_nrad++];
        memset(r, 0, sizeof *r);
        r->lat = g.lat; r->lon = g.lon; r->tipo = tipo; r->limite = limite; r->td = (int16_t)dir; r->rb = -1; r->com = 1;
        if (RT_E_AVISO(tipo)) s_navisos++;
        // fica antes dos da comunidade, que são substituídos na próxima busca
        s_ncom++;
    }
    xSemaphoreGive(s_mx);
    if (g_cfg.comunidade) juntar_pend("POST", "radars", corpo);
    audio_falar1("reporte_enviado");
    return true;
}

bool radar_adicionar_park(const char *nome, int tipo, uint8_t flags)
{
    gps_data_t g;
    gps_get(&g);
    if (!g.valid) return false;
    int rb = g.speed_kmh >= 8 ? (int)g.course_deg : -1;
    char limpo[40];
    snprintf(limpo, sizeof limpo, "%s", nome ? nome : "");
    for (char *c = limpo; *c; c++) if (*c == ';' || *c == '\n' || *c == '"' || *c == '\\') *c = ' ';
    if (!limpo[0]) {
        static int conta = 0;
        snprintf(limpo, sizeof limpo, "Park %d", ++conta);
    }
    // cartão SD
    if (sdcard_montado()) {
        FILE *f = fopen(SDCARD_RAIZ "/gb/meus_parks.txt", "a");
        if (f) {
            fprintf(f, "%.6f;%.6f;%d;%d;%s\n", g.lat, g.lon, rb, flags, limpo);
            fclose(f);
        }
    }
    // lista em memória
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (s_park && s_npark < MAX_PARK) {
        park_t *p = &s_park[s_npark++];
        memset(p, 0, sizeof *p);
        p->lat = g.lat; p->lon = g.lon; p->rb = rb; p->mao_unica = rb >= 0; p->flags = flags | PK_MEU;
        snprintf(p->nome, sizeof p->nome, "%s", limpo);
    }
    xSemaphoreGive(s_mx);
    // Firebase (mesmo formato do app SpeedGuard; vale 2 anos)
    if (g_cfg.comunidade) {
        static const char *tipos[] = {"park_free", "park_privado", "park_zona"};
        int64_t agora = agora_ms();
        char corpo[360];
        int p = snprintf(corpo, sizeof corpo,
                         "{\"fields\":{\"lat\":{\"doubleValue\":%.6f},\"lon\":{\"doubleValue\":%.6f},"
                         "\"cell\":{\"stringValue\":\"p|%s\"},\"type\":{\"stringValue\":\"%s\"},"
                         "\"createdAt\":{\"integerValue\":\"%lld\"},\"checkAfter\":{\"integerValue\":\"%lld\"}",
                         g.lat, g.lon, limpo, tipos[tipo < 0 || tipo > 2 ? 0 : tipo], (long long)agora,
                         (long long)(agora + 730LL * 86400 * 1000));
        if (rb >= 0) p += snprintf(corpo + p, sizeof corpo - p, ",\"direction\":{\"doubleValue\":%d}", rb);
        snprintf(corpo + p, sizeof corpo - p, "}}");
        juntar_pend("POST", "radars", corpo);
    }
    audio_falar1("park_guardado");
    return true;
}

bool radar_pergunta_ativa(void) { return s_pergunta; }

void radar_responder(bool ainda_la)
{
    if (!s_pergunta) return;
    s_pergunta = false;
    char cam[64];
    if (ainda_la) {
        char corpo[120];
        snprintf(corpo, sizeof corpo, "{\"fields\":{\"checkAfter\":{\"integerValue\":\"%lld\"}}}",
                 (long long)(agora_ms() + 48LL * 3600 * 1000));
        snprintf(cam, sizeof cam, "radars/%s?updateMask.fieldPaths=checkAfter", s_pergunta_id);
        juntar_pend("PATCH", cam, corpo);
    } else {
        snprintf(cam, sizeof cam, "radars/%s", s_pergunta_id);
        juntar_pend("DELETE", cam, NULL);
        // tira já da lista
        xSemaphoreTake(s_mx, portMAX_DELAY);
        for (int i = 0; i < s_nrad; i++)
            if (!strcmp(s_rad[i].id, s_pergunta_id)) s_rad[i].lat = s_rad[i].lon = 0;
        xSemaphoreGive(s_mx);
    }
    // atualiza a hora na lista local para não perguntar outra vez
    xSemaphoreTake(s_mx, portMAX_DELAY);
    for (int i = 0; i < s_nrad; i++)
        if (!strcmp(s_rad[i].id, s_pergunta_id)) s_rad[i].check = agora_ms() + 48LL * 3600 * 1000;
    xSemaphoreGive(s_mx);
}
