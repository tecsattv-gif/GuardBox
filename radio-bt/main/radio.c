// Baixa a rádio (http), descodifica (MP3 ou AAC) e guarda som pronto para o Bluetooth.
// Troca de rádio (botões ▶| |◀ do rádio do caminhão) sem desligar o Bluetooth.
#include "comum.h"
#include "util.h"
#include <errno.h>
#include <strings.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "esp_aac_dec.h"
#include "esp_mp3_dec.h"
#include "esp_audio_simple_dec.h"

#define TAG "radio"
#define PCM_N   2048    // som pronto para o Bluetooth, em quadros estéreo (46 ms)
// reserva da rádio (som comprimido), criada depois do descodificador
#define RES_MP3 16384   // 1 s a 128 kbps
#define RES_AAC 8192    // 2 s a 32 kbps, 1 s a 64 kbps
// memória livre exigida antes de abrir cada descodificador (medido em simulação, com folga para o Wi-Fi)
#define PRECISA_MP3 42000
#define PRECISA_AAC 72000   // ~49 kB do descodificador (medido na placa) + 8 kB da reserva + folga


// Reserva da rádio (som ainda comprimido), em palavras de 32 bits.
// Um só escritor (tarefa_rede) e um só leitor (tarefa_som).
static volatile uint32_t *s_res;
static size_t s_res_n;                       // em palavras
static _Atomic uint32_t s_res_e, s_res_l;    // total de palavras escritas e lidas

// Som pronto: cada quadro estéreo (2 x 16 bits) é uma palavra.
// Escritor: tarefa_som; leitor: Bluetooth.
static volatile uint32_t *s_pcm;
static _Atomic uint32_t s_pcm_e, s_pcm_l;

static size_t pcm_ha(void) { return s_pcm_e - s_pcm_l; }

// rádio que está a tocar
static char s_url[LISTA_URL], s_nome[LISTA_NOME];
static int s_idx = -1, s_n;                   // posição na lista do app (-1 = rádio única da configuração)
static _Atomic int s_passo;                   // botões carregados e ainda não tratados
static volatile int s_ir = -1;                // pedido de uma rádio pelo número
static volatile bool s_limpar;                // tarefa_rede pede à tarefa_som que largue o som da rádio anterior
static volatile bool s_trocou;                // já houve troca desde que ligou
static int s_dir = 1, s_saltos;               // para saltar rádios que não abrem

static bool pedido(void) { return s_passo || s_ir >= 0; }

static void pcm_escrever(const int16_t *d, size_t fr)
{
    for (size_t i = 0; i < fr; i++) {
        while (s_pcm_e - s_pcm_l >= PCM_N) {
            if (!g_tocando) return;
            vTaskDelay(pdMS_TO_TICKS(3));
        }
        s_pcm[s_pcm_e % PCM_N] = (uint16_t)d[i * 2] | (uint32_t)(uint16_t)d[i * 2 + 1] << 16;
        s_pcm_e++;
    }
}

static size_t res_ha(void) { return (s_res_e - s_res_l) * 4; }

static void res_escrever(const uint8_t *d, size_t n)
{
    static uint32_t w;
    static int k;
    while (n--) {
        w |= (uint32_t)*d++ << (8 * k);
        if (++k < 4) continue;
        while (s_res_e - s_res_l >= s_res_n) {
            if (!g_tocando || pedido()) { w = 0; k = 0; return; }
            vTaskDelay(pdMS_TO_TICKS(5));
        }
        s_res[s_res_e % s_res_n] = w;
        s_res_e++;
        w = 0;
        k = 0;
    }
}

static size_t res_ler(uint8_t *d, size_t max)
{
    size_t n = 0;
    while (n + 4 <= max && s_res_l != s_res_e) {
        uint32_t w = s_res[s_res_l % s_res_n];
        s_res_l++;
        for (int i = 0; i < 4; i++, w >>= 8) d[n++] = (uint8_t)w;
    }
    return n;
}
static volatile codec_t s_codec = C_OUTRO;
static int s_metaint;   // de quantos em quantos bytes vem o nome da música
static volatile uint32_t s_cortes, s_quedas, s_bytes;
static volatile int64_t s_desde;

static int ligar(const url_t *u)
{
    struct addrinfo h = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM}, *a = NULL;
    if (getaddrinfo(u->host, u->porta, &h, &a) != 0 || !a) { ESP_LOGW(TAG, "não achei %s", u->host); return -1; }
    int s = socket(AF_INET, SOCK_STREAM, 0);
    struct timeval t = {.tv_sec = 8};
    if (s >= 0) {
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof t);
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof t);
        if (connect(s, a->ai_addr, a->ai_addrlen) != 0) { close(s); s = -1; }
    }
    freeaddrinfo(a);
    if (s < 0) { ESP_LOGW(TAG, "o servidor da rádio não respondeu"); return -1; }
    char p[420];
    int n = snprintf(p, sizeof p, "GET %s HTTP/1.0\r\nHost: %s:%s\r\nUser-Agent: GuardBoxRadio/0.1\r\n"
                     "Accept: */*\r\nIcy-MetaData: 1\r\nConnection: close\r\n\r\n", u->cam, u->host, u->porta);
    if (send(s, p, n, 0) != n) { close(s); return -1; }
    return s;
}

// lê o cabeçalho byte a byte, para não comer o início do som
static bool cabecalho(int s, resp_t *r)
{
    static char c[1536];
    size_t n = 0;
    while (n < sizeof c - 1) {
        if (recv(s, c + n, 1, 0) != 1) return false;
        n++;
        if (n >= 4 && !memcmp(c + n - 4, "\r\n\r\n", 4)) break;
    }
    c[n] = 0;
    resp_ler(c, r);
    return r->codigo > 0;
}

static int abrir(void)
{
    static bool ponto_virgula = false;   // Shoutcast antigo: a página vem em "/" e o som em "/;"
    static char url[200];
    ponto_virgula = false;
    if (!url_tocavel(s_url, url, sizeof url)) { ESP_LOGE(TAG, "endereço que a ESP32 não toca (HLS?): %s", s_url); return -1; }
    if (strncasecmp(s_url, "https", 5) == 0) ESP_LOGI(TAG, "endereço https: a tentar por http");
    for (int i = 0; i < 5; i++) {
        url_t u;
        char t[200];
        if (!url_tocavel(url, t, sizeof t) || !url_ler(t, &u)) { ESP_LOGE(TAG, "endereço não aceite: %s", url); return -1; }
        strcpy(url, t);
        if (ponto_virgula && !strcmp(u.cam, "/")) strcpy(u.cam, "/;");
        int s = ligar(&u);
        if (s < 0) return -1;
        resp_t r;
        if (!cabecalho(s, &r)) { close(s); return -1; }
        ESP_LOGI(TAG, "resposta %d, som %s", r.codigo, r.codec == C_MP3 ? "MP3" : r.codec == C_AAC ? "AAC" : "?");
        if (r.codigo >= 300 && r.codigo < 400 && r.local[0]) { close(s); snprintf(url, sizeof url, "%s", r.local); continue; }
        if (r.codigo == 200 && (r.codec == C_MP3 || r.codec == C_AAC)) {
            if (s_codec == C_OUTRO) s_codec = r.codec;
            if (s_codec != r.codec) esp_restart();   // a rádio mudou de formato: começar do zero
            s_metaint = r.metaint;
            return s;
        }
        if (r.codigo == 200 && r.codec != C_MP3 && r.codec != C_AAC) {   // lista .pls/.m3u?
            static char corpo[1024];
            int n = 0, k;
            while (n < (int)sizeof corpo - 1 && (k = recv(s, corpo + n, sizeof corpo - 1 - n, 0)) > 0) n += k;
            corpo[n] = 0;
            close(s);
            if (lista_link(corpo, url, sizeof url)) { ESP_LOGI(TAG, "lista de reprodução: %s", url); continue; }
            if (r.codec == C_TEXTO && !ponto_virgula) { ponto_virgula = true; continue; }
            return -1;
        }
        close(s);
        return -1;
    }
    return -1;
}

static void guardar_idx(void)
{
    nvs_handle_t h;
    if (nvs_open("radio", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_i16(h, "atual", s_idx);
    nvs_commit(h);
    nvs_close(h);
}

static bool escolher(int i)   // carrega a rádio i da lista
{
    if (s_n <= 0) return false;
    i = ((i % s_n) + s_n) % s_n;
    if (!lista_ler(i, s_nome, sizeof s_nome, s_url, sizeof s_url)) return false;
    s_idx = i;
    return true;
}

// troca de rádio: larga a anterior (descodificador e reserva) e escolhe a nova
static void trocar(int i)
{
    if (!escolher(i)) return;
    ESP_LOGI(TAG, ">>> rádio %d de %d: %s", s_idx + 1, s_n, s_nome);
    bt_titulos(s_nome, "");
    guardar_idx();
    s_trocou = true;
    s_limpar = true;
    for (int k = 0; k < 300 && s_limpar; k++) vTaskDelay(pdMS_TO_TICKS(10));
}

static void tratar_pedidos(void)
{
    int ir = s_ir, p = atomic_exchange(&s_passo, 0);
    s_ir = -1;
    if (ir >= 0) { s_dir = 1; s_saltos = 0; trocar(ir); }
    else if (p) { s_dir = p > 0 ? 1 : -1; s_saltos = 0; trocar(s_idx + p); }
}

static void tarefa_rede(void *x)
{
    static uint8_t b[1460];
    static icy_t icy;
    int falhas = 0;
    bt_titulos(s_nome, "");
    while (true) {
        if (pedido()) { tratar_pedidos(); falhas = 0; }
        if (!g_wifi) { g_sit = SIT_SEM_WIFI; vTaskDelay(pdMS_TO_TICKS(500)); continue; }
        if (!g_tocando) { vTaskDelay(pdMS_TO_TICKS(200)); continue; }
        int s = abrir();
        if (s < 0) {
            g_sit = SIT_SEM_RADIO;
            // depois de carregar no botão: se a rádio não abre, passa à seguinte no mesmo sentido
            if (s_trocou && g_wifi && ++falhas >= 2 && s_n > 1 && s_saltos < s_n - 1) {
                s_saltos++;
                falhas = 0;
                ESP_LOGW(TAG, "%s não abre: a saltar", s_nome);
                trocar(s_idx + s_dir);
                continue;
            }
            for (int k = 0; k < 30 && !pedido(); k++) vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        falhas = 0;
        s_saltos = 0;
        if (g_sit != SIT_ERRO_SOM) g_sit = SIT_OK;
        icy_ini(&icy, s_metaint);
        while (g_tocando && g_wifi && !pedido()) {
            int n = recv(s, b, sizeof b, 0);
            if (n <= 0) { ESP_LOGW(TAG, "a ligação à rádio caiu (%d)", n < 0 ? errno : 0); s_quedas++; break; }
            s_bytes += n;
            n = icy_filtrar(&icy, b, n);
            if (icy.novo) {
                icy.novo = false;
                ESP_LOGI(TAG, "a tocar: %s", icy.titulo);
                bt_titulos(s_nome, icy.titulo);
            }
            if (!n) continue;
            for (int i = 0; i < 100 && !s_res; i++) vTaskDelay(pdMS_TO_TICKS(50));   // o descodificador abre primeiro
            if (!s_res) break;
            res_escrever(b, n);
        }
        close(s);
        vTaskDelay(pdMS_TO_TICKS(300));
    }
}

static esp_audio_simple_dec_handle_t abrir_dec(codec_t c)
{
    if (heap_caps_get_free_size(MALLOC_CAP_8BIT) < (c == C_AAC ? PRECISA_AAC : PRECISA_MP3)) {
        ESP_LOGE(TAG, "memória a menos para tocar %s: livre %u", c == C_AAC ? "AAC" : "MP3", (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT));
        return NULL;
    }
    esp_aac_dec_cfg_t a = ESP_AAC_DEC_CONFIG_DEFAULT();
    a.aac_plus_enable = true;
    esp_audio_simple_dec_cfg_t d = {.dec_type = c == C_MP3 ? ESP_AUDIO_SIMPLE_DEC_TYPE_MP3 : ESP_AUDIO_SIMPLE_DEC_TYPE_AAC};
    if (c == C_AAC) { d.dec_cfg = &a; d.cfg_size = sizeof a; }
    esp_audio_simple_dec_handle_t h = NULL;
    int e = esp_audio_simple_dec_open(&d, &h);
    if (e != ESP_AUDIO_ERR_OK) ESP_LOGE(TAG, "descodificador: erro %d (livre %u)", e, (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT));
    return e == ESP_AUDIO_ERR_OK ? h : NULL;
}

static void tarefa_som(void *x)
{
    static uint8_t in[1024];
    static int16_t saida[256 * 2];
    static conv_t cv;
    uint32_t cap = 4608;
    uint8_t *pcm = malloc(cap);
    esp_audio_simple_dec_handle_t h = NULL;
    bool encher = true, tocou = false, info_dita = false;
    int falhas = 0;
    while (true) {
        if (s_limpar) {   // outra rádio: começa do zero (pode ser outro formato)
            if (h) { esp_audio_simple_dec_close(h); h = NULL; }
            uint32_t *m = (uint32_t *)s_res;
            s_res = NULL;
            free(m);
            s_res_e = s_res_l = 0;
            s_codec = C_OUTRO;
            encher = true;
            tocou = info_dita = false;
            falhas = 0;
            s_limpar = false;
            continue;
        }
        if (!h) {
            if (s_codec == C_OUTRO || !pcm) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
            h = abrir_dec(s_codec);
            if (!h && s_trocou) {   // memória partida depois de trocar de formato: recomeça já na rádio nova
                ESP_LOGW(TAG, "a reiniciar para abrir o formato da rádio nova");
                vTaskDelay(pdMS_TO_TICKS(100));
                esp_restart();
            }
            if (!h) { g_sit = SIT_ERRO_SOM; vTaskDelay(pdMS_TO_TICKS(5000)); continue; }
            if (!s_res) {
                size_t r = s_codec == C_AAC ? RES_AAC : RES_MP3;
                uint32_t *m = malloc(r);
                if (!m) { r = 4096; m = malloc(r); }
                if (!m) { esp_audio_simple_dec_close(h); h = NULL; g_sit = SIT_ERRO_SOM; vTaskDelay(pdMS_TO_TICKS(5000)); continue; }
                s_res_n = r / 4;
                s_res = m;
                ESP_LOGI(TAG, "descodificador aberto, reserva %u, memória livre %u", (unsigned)r, (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT));
            }
        }
        if (encher) {   // junta som antes de começar (ou depois de um corte)
            if (!s_res || res_ha() < s_res_n * 3) { vTaskDelay(pdMS_TO_TICKS(50)); continue; }
            encher = false;
            if (!s_desde) s_desde = esp_timer_get_time();
        }
        size_t n = res_ler(in, sizeof in);
        if (!n) {
            vTaskDelay(pdMS_TO_TICKS(10));
            if (!g_tocando) { encher = true; tocou = false; continue; }
            if (tocou && pcm_ha() < 512) { s_cortes++; encher = true; tocou = false; ESP_LOGW(TAG, "corte no som n.º %lu", (unsigned long)s_cortes); }
            continue;
        }
        esp_audio_simple_dec_raw_t raw = {.buffer = in, .len = n};
        while (raw.len) {
            esp_audio_simple_dec_out_t o = {.buffer = pcm, .len = cap};
            raw.consumed = 0;
            int e = esp_audio_simple_dec_process(h, &raw, &o);
            if (e == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH && o.needed_size > cap) {
                uint8_t *m = realloc(pcm, o.needed_size);
                if (!m) { g_sit = SIT_ERRO_SOM; break; }
                pcm = m;
                cap = o.needed_size;
                continue;
            }
            if (e != ESP_AUDIO_ERR_OK && e != ESP_AUDIO_ERR_DATA_LACK && e != ESP_AUDIO_ERR_CONTINUE) {
                if (++falhas > 30) {   // dados estragados: recomeçar o descodificador
                    ESP_LOGW(TAG, "descodificador recomeçado (erro %d)", e);
                    esp_audio_simple_dec_close(h);
                    h = NULL;
                    falhas = 0;
                }
                break;
            }
            raw.buffer += raw.consumed;
            raw.len -= raw.consumed;
            if (o.decoded_size) {
                falhas = 0;
                esp_audio_simple_dec_info_t f = {0};
                esp_audio_simple_dec_get_info(h, &f);
                if (f.bits_per_sample != 16 || f.channel < 1 || f.channel > 2 || f.sample_rate < 8000) break;
                if (!info_dita) {
                    info_dita = true;
                    ESP_LOGI(TAG, "som: %lu Hz, %d canal(is), %lu kbps", (unsigned long)f.sample_rate, f.channel, (unsigned long)f.bitrate / 1000);
                }
                const int16_t *p = (const int16_t *)pcm;
                size_t fr = o.decoded_size / (2 * f.channel);
                while (fr) {
                    size_t us = 0, k = conv(&cv, f.sample_rate, f.channel, p, fr, &us, saida, 256);
                    p += us * f.channel;
                    fr -= us;
                    pcm_escrever(saida, k);
                    if (!us && !k) break;
                }
                tocou = true;
                g_sit = SIT_OK;
            } else if (!raw.consumed) break;
        }
    }
}

size_t radio_ler_pcm(uint8_t *d, size_t n)
{
    if (!s_pcm) return 0;
    size_t fr = n / 4, ha = pcm_ha();
    if (fr > ha) fr = ha;
    for (size_t i = 0; i < fr; i++) {
        uint32_t w = s_pcm[s_pcm_l % PCM_N];
        s_pcm_l++;
        memcpy(d + i * 4, &w, 4);
    }
    return fr * 4;
}

void radio_mudar(int passo) { s_passo += passo; }   // chamado pelo Bluetooth: só regista
void radio_ir(int n) { if (n >= 1 && n <= s_n) s_ir = n - 1; }

void radio_estado(char *out, size_t n)
{
    int k = snprintf(out, n, "rádio %d/%d %s | ", s_idx + 1, s_n, s_nome);
    if (k < 0 || (size_t)k >= n) return;
    out += k;
    n -= k;
    snprintf(out, n, "reserva %u%%, %lu kB baixados, %lu cortes, %lu quedas, a tocar há %lld min",
             s_res ? (unsigned)(res_ha() * 25 / s_res_n) : 0, (unsigned long)s_bytes / 1024,
             (unsigned long)s_cortes, (unsigned long)s_quedas,
             s_desde ? (esp_timer_get_time() - s_desde) / 60000000 : 0);
}

void radio_iniciar(void)
{
    s_n = lista_total();
    int16_t a = 0;
    nvs_handle_t h;
    if (nvs_open("radio", NVS_READONLY, &h) == ESP_OK) { nvs_get_i16(h, "atual", &a); nvs_close(h); }
    if (!escolher(a)) {   // sem lista do app: a rádio da configuração
        s_n = 0;
        s_idx = -1;
        snprintf(s_url, sizeof s_url, "%s", g_cfg.url);
        snprintf(s_nome, sizeof s_nome, "rádio da configuração");
    }
    ESP_LOGI(TAG, "a tocar %s (%s)", s_nome, s_url);
    esp_mp3_dec_register();
    esp_aac_dec_register();
    s_pcm = malloc(PCM_N * 4);
    if (!s_pcm) { ESP_LOGE(TAG, "sem memória"); abort(); }
    ESP_LOGI(TAG, "memória livre %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT));
    xTaskCreatePinnedToCore(tarefa_rede, "rede", 4096, NULL, 6, NULL, 1);
    xTaskCreatePinnedToCore(tarefa_som, "som", 6144, NULL, 5, NULL, 1);
}
