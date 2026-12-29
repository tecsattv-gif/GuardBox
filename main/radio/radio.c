// Baixa a rádio (http ou https), descodifica (MP3, AAC, AAC+) e entrega o som: ao Bluetooth (mistura.c) ou ao alto-falante (audio.c).
#include "comum.h"
#include "util.h"
#include "dsp.h"
#include "fio.h"
#include "pinos.h"
#include "../audio.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_attr.h"
#include "esp_aac_dec.h"
#include "esp_audio_simple_dec.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mp3_dec.h"
#include "esp_tls.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"

#define TAG "radio"
#define RES_N     (256 * 1024)   // som comprimido na PSRAM: 16 s a 128 kbps

// Reserva: um só escritor (tarefa_rede) e um só leitor (tarefa_som)
static uint8_t *s_res;
static _Atomic uint32_t s_e, s_l;
static size_t res_ha(void) { return s_e - s_l; }

static SemaphoreHandle_t s_mx;                // protege s_st
static radio_t s_st;
static char s_url[LISTA_URL];
static int s_idx = -1, s_n;
static _Atomic int s_passo;
static volatile int s_ir = -1, s_vol = 40, s_volbt = 100;
static volatile bool s_tocar = false, s_lista = true, s_limpar;
static volatile int s_codec = C_OUTRO;
static int s_metaint, s_dir;                  // s_dir: sentido a seguir se a rádio não abrir (0 = fica)

static bool s_avulsa;                         // a tocar uma rádio da busca; s_idx fica na última da lista
static volatile bool s_pedir_av;
static char s_av_nome[LISTA_NOME], s_av_url[LISTA_URL];

static bool pedido(void) { return s_passo || s_ir >= 0 || s_pedir_av || !s_tocar || s_lista; }

static void por_estado(rest_t e)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    s_st.est = e;
    xSemaphoreGive(s_mx);
}

static void por_musica(const char *m)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (strcasestr(m, "now playing info")) m = "";   // texto de fábrica que a rádio não trocou
    para_utf8(m, s_st.musica, sizeof s_st.musica);
    xSemaphoreGive(s_mx);
}

// ------------------------------------------------------------ ligação
static esp_tls_t *ligar(const url_t *u)
{
    esp_tls_t *t = esp_tls_init();
    if (!t) return NULL;
    esp_tls_cfg_t c = {.timeout_ms = 10000, .is_plain_tcp = !u->tls};
    if (u->tls) c.crt_bundle_attach = esp_crt_bundle_attach;
    if (esp_tls_conn_new_sync(u->host, strlen(u->host), atoi(u->porta), &c, t) != 1) {
        ESP_LOGW(TAG, "%s:%s não respondeu", u->host, u->porta);
        esp_tls_conn_destroy(t);
        return NULL;
    }
    static char p[700];
    bool normal = !strcmp(u->porta, u->tls ? "443" : "80");
    int n = snprintf(p, sizeof p, "GET %s HTTP/1.0\r\nHost: %s%s%s\r\nUser-Agent: RadioNet/" VERSAO "\r\n"
                     "Accept: */*\r\nIcy-MetaData: 1\r\nConnection: close\r\n\r\n",
                     u->cam, u->host, normal ? "" : ":", normal ? "" : u->porta);
    for (int k = 0; k < n;) {
        int r = esp_tls_conn_write(t, p + k, n - k);
        if (r <= 0) { esp_tls_conn_destroy(t); return NULL; }
        k += r;
    }
    return t;
}

static bool cabecalho(esp_tls_t *t, resp_t *r)   // byte a byte, para não comer o início do som
{
    static EXT_RAM_BSS_ATTR char c[3072];
    size_t n = 0;
    while (n < sizeof c - 1) {
        if (esp_tls_conn_read(t, c + n, 1) != 1) return false;
        n++;
        if (n >= 4 && !memcmp(c + n - 4, "\r\n\r\n", 4)) break;
    }
    c[n] = 0;
    resp_ler(c, r);
    return r->codigo > 0;
}

static esp_tls_t *abrir_url(const char *inicio)
{
    static char url[512], t2[512];
    static EXT_RAM_BSS_ATTR url_t u, ant;
    static EXT_RAM_BSS_ATTR resp_t r;
    bool pv = false;   // Shoutcast antigo: a página vem em "/" e o som em "/;"
    snprintf(url, sizeof url, "%s", inicio);
    for (int i = 0; i < 6; i++) {
        if (url[0] == '/' && i) {   // redirecionamento relativo
            snprintf(t2, sizeof t2, "%s://%s:%s%.300s", ant.tls ? "https" : "http", ant.host, ant.porta, url);
            strcpy(url, t2);
        }
        if (!url_tocavel(url, t2, sizeof t2) || !url_ler(t2, &u)) { ESP_LOGE(TAG, "endereço não aceite: %s", url); return NULL; }
        ant = u;
        if (pv && !strcmp(u.cam, "/")) strcpy(u.cam, "/;");
        esp_tls_t *t = ligar(&u);
        if (!t) return NULL;
        if (!cabecalho(t, &r)) { ESP_LOGW(TAG, "resposta sem cabeçalho"); esp_tls_conn_destroy(t); return NULL; }
        ESP_LOGI(TAG, "resposta %d, som %s", r.codigo, r.codec == C_MP3 ? "MP3" : r.codec == C_AAC ? "AAC" : "?");
        if (r.codigo >= 300 && r.codigo < 400 && r.local[0]) {
            esp_tls_conn_destroy(t);
            snprintf(url, sizeof url, "%s", r.local);
            continue;
        }
        if (r.codigo == 200 && (r.codec == C_MP3 || r.codec == C_AAC)) {
            if (s_codec != C_OUTRO && s_codec != (int)r.codec) {   // mudou de formato a meio
                s_limpar = true;
                for (int k = 0; k < 300 && s_limpar; k++) vTaskDelay(pdMS_TO_TICKS(10));
            }
            s_codec = r.codec;
            s_metaint = r.metaint;
            return t;
        }
        if (r.codigo == 200) {   // lista .pls/.m3u?
            static EXT_RAM_BSS_ATTR char corpo[2048];
            int n = 0, k;
            while (n < (int)sizeof corpo - 1 && (k = esp_tls_conn_read(t, corpo + n, sizeof corpo - 1 - n)) > 0) n += k;
            corpo[n] = 0;
            esp_tls_conn_destroy(t);
            if (lista_link(corpo, url, sizeof url)) { ESP_LOGI(TAG, "lista de reprodução: %s", url); continue; }
            if (r.codec == C_TEXTO && !pv) { pv = true; continue; }
            return NULL;
        }
        esp_tls_conn_destroy(t);
        return NULL;
    }
    return NULL;
}

static esp_tls_t *abrir(void)
{
    esp_tls_t *t = abrir_url(s_url);
    if (!t && !strncmp(s_url, "https://", 8) && !pedido()) {   // certificado estragado: tenta sem https
        static char h[LISTA_URL];
        snprintf(h, sizeof h, "http://%s", s_url + 8);
        ESP_LOGI(TAG, "a tentar por http");
        t = abrir_url(h);
    }
    return t;
}

// ------------------------------------------------------------ escolha da rádio
static void escolher(int i)
{
    char nome[LISTA_NOME] = "";
    static char url[LISTA_URL];
    int n = s_n;
    if (s_avulsa) {
        i = s_idx;
        xSemaphoreTake(s_mx, portMAX_DELAY);
        strcpy(nome, s_av_nome);
        strcpy(url, s_av_url);
        xSemaphoreGive(s_mx);
    } else if (n > 0) {
        i = ((i % n) + n) % n;
        if (!lista_ler(i, nome, sizeof nome, url, sizeof url)) url[0] = 0;
    } else {
        i = 0;
        snprintf(url, sizeof url, URL_PADRAO);
        snprintf(nome, sizeof nome, "Studio Souto Sertanejo Raiz");
    }
    bool minha = !s_avulsa && n && lista_minha(i);
    xSemaphoreTake(s_mx, portMAX_DELAY);
    strcpy(s_url, url);
    s_idx = i;
    s_st.idx = s_avulsa ? -1 : i;
    s_st.n = n;
    s_st.avulsa = s_avulsa;
    s_st.minha = minha;
    s_st.musica[0] = s_st.formato[0] = 0;
    s_st.hz = s_st.canais = s_st.kbps = 0;
    s_st.est = R_LIGAR;
    snprintf(s_st.nome, sizeof s_st.nome, "%s", nome);
    xSemaphoreGive(s_mx);
    ESP_LOGI(TAG, ">>> rádio %d de %d: %s", s_idx + 1, s_n, nome);
}

static void largar_som(void)
{
    s_limpar = true;
    for (int k = 0; k < 300 && s_limpar; k++) vTaskDelay(pdMS_TO_TICKS(10));
}

static void trocar(int i)
{
    escolher(i);
    largar_som();
    if (!s_avulsa) num_gravar("atual", s_idx);
}

static void atualizar_lista(void)
{
    s_lista = false;
    static char ant[LISTA_URL], u[LISTA_URL];
    strcpy(ant, s_url);
    por_estado(R_LISTA);
    int n = lista_baixar();
    ESP_LOGI(TAG, "lista do app: %d (guardadas %d)", n, lista_total());
    bool tinha = s_n > 0;
    s_n = lista_total();
    int novo = 0;
    if (s_avulsa) novo = s_idx < s_n ? s_idx : 0;
    else if (tinha) {
        novo = s_idx < s_n ? s_idx : 0;
        for (int i = 0; i < s_n; i++) if (lista_ler(i, NULL, 0, u, sizeof u) && !strcmp(u, ant)) { novo = i; break; }
    }
    escolher(novo);
    if (strcmp(ant, s_url)) largar_som();
    xSemaphoreTake(s_mx, portMAX_DELAY);
    s_st.versao_lista++;
    xSemaphoreGive(s_mx);
}

static void tarefa_rede(void *x)
{
    static uint8_t b[2048];
    static icy_t icy;
    int falhas = 0, saltos = 0;
    while (true) {
        int ir = s_ir, p = atomic_exchange(&s_passo, 0);
        s_ir = -1;
        if (ir >= 0 || p) s_avulsa = false;
        if (s_pedir_av) { s_pedir_av = false; s_avulsa = true; s_dir = 0; saltos = falhas = 0; trocar(0); continue; }
        if (ir >= 0) { s_dir = 0; saltos = falhas = 0; trocar(ir); }
        else if (p) { s_dir = p > 0 ? 1 : -1; saltos = falhas = 0; for (int i = s_idx, k = (p > 0 ? p : -p); ; ) { i = fav_seguinte(i, s_dir, s_n); if (--k <= 0) { trocar(i); break; } } }
        if (!s_tocar) {
            if (res_ha() || s_codec != C_OUTRO) largar_som();
            por_estado(R_PARADA);
            vTaskDelay(pdMS_TO_TICKS(100));
            if (!s_lista || !g_wifi) continue;
        }
        if (!g_wifi) { por_estado(R_SEM_WIFI); vTaskDelay(pdMS_TO_TICKS(200)); continue; }
        if (s_lista) { atualizar_lista(); continue; }
        if (!res_ha()) por_estado(R_LIGAR);
        esp_tls_t *t = s_url[0] ? abrir() : NULL;
        if (!t) {
            if (pedido() || !g_wifi) continue;
            falhas++;
            if (!res_ha()) por_estado(R_ERRO);
            // depois de carregar em anterior/próxima: se não abre, segue no mesmo sentido
            if (s_dir && falhas >= 2 && s_n > 1 && saltos < s_n - 1) {
                saltos++;
                falhas = 0;
                ESP_LOGW(TAG, "não abre: a saltar");
                trocar(fav_seguinte(s_idx, s_dir, s_n));
                continue;
            }
            for (int k = 0; k < 30 && !pedido(); k++) vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        falhas = saltos = 0;
        s_dir = 0;
        icy_ini(&icy, s_metaint);
        while (g_wifi && !pedido()) {
            int n = esp_tls_conn_read(t, b, sizeof b);
            if (n <= 0) { ESP_LOGW(TAG, "a ligação à rádio caiu (%d)", n); s_st.quedas++; break; }
            n = icy_filtrar(&icy, b, n);
            if (icy.novo) { icy.novo = false; por_musica(icy.titulo); ESP_LOGI(TAG, "a tocar: %s", icy.titulo); }
            for (int k = 0; k < n && !pedido();) {
                size_t livre = RES_N - res_ha();
                if (livre < 1) { vTaskDelay(pdMS_TO_TICKS(20)); continue; }
                size_t pos = s_e % RES_N, q = n - k;
                if (q > livre) q = livre;
                if (q > RES_N - pos) q = RES_N - pos;
                memcpy(s_res + pos, b + k, q);
                s_e += q;
                k += q;
            }
        }
        esp_tls_conn_destroy(t);
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}

// ------------------------------------------------------------ som
static esp_audio_simple_dec_handle_t abrir_dec(int c)
{
    esp_aac_dec_cfg_t a = ESP_AAC_DEC_CONFIG_DEFAULT();
    a.aac_plus_enable = true;
    esp_audio_simple_dec_cfg_t d = {.dec_type = c == C_MP3 ? ESP_AUDIO_SIMPLE_DEC_TYPE_MP3 : ESP_AUDIO_SIMPLE_DEC_TYPE_AAC};
    if (c == C_AAC) { d.dec_cfg = &a; d.cfg_size = sizeof a; }
    esp_audio_simple_dec_handle_t h = NULL;
    int e = esp_audio_simple_dec_open(&d, &h);
    if (e != ESP_AUDIO_ERR_OK) { ESP_LOGE(TAG, "descodificador: erro %d", e); return NULL; }
    return h;
}

static void som_sair(int16_t *d, size_t fr)
{
    static float e[512], r[512];
    static int16_t bl[FIO_FR * 2];
    static size_t nb;
    dsp_som(d, e, r, fr);
    if (lig_ativa()) {   // para o Pioneer: estéreo, em blocos certos, ao ritmo da plaquinha
        float g = s_volbt * s_volbt / 10000.0f;
        for (size_t i = 0; i < fr; i++) {
            bl[nb * 2] = (int16_t)(e[i] * g);
            bl[nb * 2 + 1] = (int16_t)(r[i] * g);
            if (++nb == FIO_FR) { nb = 0; mist_bloco(bl); }
        }
        return;
    }
    nb = 0;
    // o alto-falante é um só: junta os dois canais. Volume com curva, para o início não ser alto de mais
    if (lig_espera()) { audio_musica(NULL, fr); return; }   // calado, mas a rádio segue o seu ritmo
    float g = s_vol * s_vol / 20000.0f;
    for (size_t i = 0; i < fr; i++) e[i] = (e[i] + r[i]) * g;
    if (REFORCO > 1) dsp_forte(e, fr, REFORCO);
    for (size_t i = 0; i < fr; i++) d[i * 2] = d[i * 2 + 1] = (int16_t)e[i];
    audio_musica(d, fr);
}

static int kbps_certo(int v)   // o descodificador nem sempre diz: mede-se e arredonda-se ao valor habitual
{
    static const int k[] = {24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320};
    for (size_t i = 0; i < sizeof k / sizeof *k; i++) if (abs(v - k[i]) * 100 <= k[i] * 6) return k[i];
    return v;
}

static void tarefa_som(void *x)
{
    static uint8_t in[1536];
    static int16_t saida[512 * 2];
    static conv_t cv;
    uint32_t cap = 16384;
    uint8_t *pcm = malloc(cap);
    esp_audio_simple_dec_handle_t h = NULL;
    bool encher = true, dita = false;
    size_t minimo = 24000;   // antes de começar; depois de um corte junta o dobro
    int falhas = 0, espera = 0;
    size_t mudo = 0;   // bytes gastos sem sair som
    int cod = C_OUTRO, erradas = 0;     // formato verdadeiro; vezes que não se percebeu
    static EXT_RAM_BSS_ATTR uint8_t olha[16384];
    uint32_t gastos = 0, tocados = 0;   // para medir os kbps
    while (true) {
        if (s_limpar) {
            if (h) { esp_audio_simple_dec_close(h); h = NULL; }
            s_l = s_e;
            s_codec = C_OUTRO;
            encher = true;
            dita = false;
            minimo = 24000;
            falhas = 0;
            gastos = tocados = 0;
            cod = C_OUTRO;
            erradas = 0;
            s_limpar = false;
            continue;
        }
        if (s_codec == C_OUTRO) { vTaskDelay(pdMS_TO_TICKS(30)); continue; }
        if (erradas >= 6) {   // não é MP3 nem AAC: deita fora e avisa
            s_l = s_e;
            por_estado(R_FORMATO);
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        if (encher) {
            // rádios de poucos kbps: ao fim de 4 s começa com menos
            espera = res_ha() ? espera + 30 : 0;
            if (res_ha() < minimo && !(espera > 4000 && res_ha() > minimo / 3)) {
                xSemaphoreTake(s_mx, portMAX_DELAY);
                if (s_st.est == R_LIGAR || s_st.est == R_TOCAR) s_st.est = R_CARREGAR;
                xSemaphoreGive(s_mx);
                vTaskDelay(pdMS_TO_TICKS(30));
                continue;
            }
            encher = false;
            espera = 0;
        }
        if (cod == C_OUTRO) {
            size_t q = res_ha() < sizeof olha ? res_ha() : sizeof olha;
            for (size_t i = 0; i < q; i++) olha[i] = s_res[(s_l + i) % RES_N];
            cod = farejar(olha, q);
            if (cod == C_OUTRO) {
                ESP_LOGW(TAG, "som por identificar: %02x %02x %02x %02x %02x %02x %02x %02x", olha[0], olha[1], olha[2], olha[3], olha[4], olha[5], olha[6], olha[7]);
                erradas++;
                s_l += q / 2;
                encher = true;
                continue;
            }
            if (cod != s_codec) ESP_LOGW(TAG, "a rádio diz %s mas manda %s", s_codec == C_MP3 ? "MP3" : "AAC", cod == C_MP3 ? "MP3" : "AAC");
        }
        if (!h && !(h = abrir_dec(cod))) { vTaskDelay(pdMS_TO_TICKS(1000)); continue; }
        size_t ha = res_ha(), pos = s_l % RES_N, n = sizeof in;
        if (!ha) {
            s_st.cortes++;
            ESP_LOGW(TAG, "corte no som n.º %lu", (unsigned long)s_st.cortes);
            encher = true;
            minimo = 48000;
            continue;
        }
        if (n > ha) n = ha;
        if (n > RES_N - pos) n = RES_N - pos;
        memcpy(in, s_res + pos, n);
        s_l += n;
        esp_audio_simple_dec_raw_t raw = {.buffer = in, .len = n};
        while (raw.len && !s_limpar) {
            esp_audio_simple_dec_out_t o = {.buffer = pcm, .len = cap};
            raw.consumed = 0;
            int e = esp_audio_simple_dec_process(h, &raw, &o);
            if (e == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH && o.needed_size > cap) {
                uint8_t *m = realloc(pcm, o.needed_size);
                if (!m) break;
                pcm = m;
                cap = o.needed_size;
                continue;
            }
            if (e != ESP_AUDIO_ERR_OK && e != ESP_AUDIO_ERR_DATA_LACK && e != ESP_AUDIO_ERR_CONTINUE) {
                if (++falhas > 30) {
                    ESP_LOGW(TAG, "descodificador recomeçado (erro %d)", e);
                    esp_audio_simple_dec_close(h);
                    h = NULL;
                    falhas = 0;
                }
                break;
            }
            raw.buffer += raw.consumed;
            raw.len -= raw.consumed;
            gastos += raw.consumed;
            mudo = o.decoded_size ? 0 : mudo + raw.consumed;
            if (mudo > 6000) {   // rádios que tocam arquivos em sequência: no fim de um, o descodificador cala-se
                ESP_LOGW(TAG, "descodificador calado: recomeçado");
                esp_audio_simple_dec_close(h);
                h = NULL;
                mudo = 0;
                break;
            }
            if (!o.decoded_size) { if (!raw.consumed) break; continue; }
            falhas = 0;
            esp_audio_simple_dec_info_t f = {0};
            esp_audio_simple_dec_get_info(h, &f);
            if (f.bits_per_sample != 16 || f.channel < 1 || f.channel > 2 || f.sample_rate < 8000) break;
            xSemaphoreTake(s_mx, portMAX_DELAY);
            if (s_st.est != R_PARADA && s_st.est != R_LISTA) s_st.est = R_TOCAR;
            s_st.hz = f.sample_rate;
            s_st.canais = f.channel;
            strcpy(s_st.formato, cod == C_MP3 ? "MP3" : "AAC");
            xSemaphoreGive(s_mx);
            if (!dita) { dita = true; ESP_LOGI(TAG, "som: %lu Hz, %d canal(is), %lu kbps", (unsigned long)f.sample_rate, f.channel, (unsigned long)f.bitrate / 1000); }
            tocados += o.decoded_size / (2 * f.channel);
            if (tocados >= f.sample_rate * 6 && !s_st.kbps) s_st.kbps = kbps_certo((uint64_t)gastos * 8 * f.sample_rate / tocados / 1000);
            const int16_t *p = (const int16_t *)pcm;
            size_t fr = o.decoded_size / (2 * f.channel);
            while (fr && !s_limpar) {
                size_t us = 0, k = conv(&cv, f.sample_rate, f.channel, p, fr, &us, saida, 512);
                p += us * f.channel;
                fr -= us;
                if (k) som_sair(saida, k);
                if (!us && !k) break;
            }
        }
    }
}

// ------------------------------------------------------------ para a tela
void radio_estado(radio_t *o)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    *o = s_st;
    xSemaphoreGive(s_mx);
    o->reserva = res_ha() * 100 / RES_N;
}
void radio_mudar(int passo) { s_tocar = true; s_passo += passo; }
void radio_ir(int i) { s_tocar = true; s_ir = i; }
void radio_avulsa(const char *nome, const char *url)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    snprintf(s_av_nome, sizeof s_av_nome, "%s", nome);
    snprintf(s_av_url, sizeof s_av_url, "%s", url);
    xSemaphoreGive(s_mx);
    s_tocar = true;
    s_pedir_av = true;
}
bool radio_guardar(void)   // continua a tocar, sem voltar a ligar
{
    if (!s_avulsa || s_pedir_av) return false;
    int i = lista_juntar(s_av_nome, s_av_url);
    if (i < 0) return false;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    s_n = s_st.n = lista_total();
    s_idx = s_st.idx = i;
    s_avulsa = s_st.avulsa = false;
    s_st.minha = true;
    s_st.versao_lista++;
    xSemaphoreGive(s_mx);
    num_gravar("atual", i);
    nuvem_pedir(20);   // dá tempo a quem se enganou
    return true;
}
void radio_tirar(void)     // sai da lista mas continua a tocar, como achada: dá para voltar atrás
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    int i = s_idx;
    bool pode = !s_avulsa && s_st.minha && !pedido();
    if (pode) { strcpy(s_av_nome, s_st.nome); strcpy(s_av_url, s_url); }
    xSemaphoreGive(s_mx);
    if (!pode || !lista_tirar(i)) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    s_n = s_st.n = lista_total();
    s_idx = i > 0 ? i - 1 : 0;
    s_avulsa = s_st.avulsa = true;
    s_st.minha = false;
    s_st.idx = -1;
    s_st.versao_lista++;
    i = s_idx;
    xSemaphoreGive(s_mx);
    num_gravar("atual", i);
    if (apagar_total()) nuvem_pedir(20);   // dá tempo a quem se enganou
}
void radio_lista_mudou(void)
{
    static char u[LISTA_URL];
    int t = lista_total(), novo = -1;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    bool ver = !s_avulsa && !pedido();
    char *url = s_url;   // só a tarefa da rádio a muda, e com este cadeado
    if (ver) for (int i = 0; i < t && novo < 0; i++) if (lista_ler(i, NULL, 0, u, sizeof u) && !strcmp(u, url)) novo = i;
    s_n = s_st.n = t;
    if (novo >= 0) { s_idx = s_st.idx = novo; s_st.minha = lista_minha(novo); }
    s_st.versao_lista++;
    xSemaphoreGive(s_mx);
    if (novo >= 0) num_gravar("atual", novo);
}
void radio_tocar(bool sim) { s_tocar = sim; }
bool radio_a_tocar(void) { return s_tocar; }
void radio_atualizar_lista(void) { s_lista = true; }
// um volume para o alto-falante e outro para o Pioneer: mexe no que está a tocar
void radio_volume(int v)
{
    v = v < 0 ? 0 : v > 100 ? 100 : v;
    if (NA_SAIDA_BT) s_volbt = v; else s_vol = v;
}
int radio_volume_atual(void) { return NA_SAIDA_BT ? s_volbt : s_vol; }
void radio_volume_guardar(void) { bool bt = NA_SAIDA_BT; num_gravar(bt ? "volbt" : "vol", bt ? s_volbt : s_vol); }

void radio_iniciar(void)
{
    s_mx = xSemaphoreCreateMutex();
    s_res = heap_caps_malloc(RES_N, MALLOC_CAP_SPIRAM);
    if (!s_mx || !s_res) { ESP_LOGE(TAG, "sem memória"); return; }
    s_vol = num_ler("vol", 40);
    s_volbt = num_ler("volbt", 100);
    for (int i = 0; i < EQ_N; i++) { char k[5] = {'e', 'q', (char)('0' + i)}; dsp_eq(i, num_ler(k, 0)); }
    esp_mp3_dec_register();
    esp_aac_dec_register();
    s_n = lista_total();
    char c[24];
    lista_codigo(c, sizeof c);
    s_lista = c[0] != 0;
    escolher(num_ler("atual", 0));
    s_tocar = num_ler("liga", 0) != 0;   // volta como estava
    if (radionet_esp_bluetooth()) lig_iniciar();
    xTaskCreatePinnedToCoreWithCaps(tarefa_rede, "rd_rede", 16384, NULL, 4, NULL, 1, MALLOC_CAP_SPIRAM);
    xTaskCreatePinnedToCoreWithCaps(tarefa_som, "rd_som", 32768, NULL, 8, NULL, 1, MALLOC_CAP_SPIRAM);
}
