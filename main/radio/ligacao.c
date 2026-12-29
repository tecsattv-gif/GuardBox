// Fios até à plaquinha do Bluetooth: FIO_A e FIO_B (pinos.h de cada placa). Descobre sozinha qual dos dois é qual:
// só escuta (não manda nada) até ouvir a plaquinha num deles; aí usa o outro para falar.
#include "comum.h"
#include "fio.h"
#include "pinos.h"
#include <stdio.h>
#include <string.h>
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "freertos/idf_additions.h"

#define TAG "fios"
#define PORTA UART_NUM_2      // a da ponte antiga; o GPS usa a 1
static const int s_pino[2] = {FIO_A, FIO_B};
static volatile int64_t s_viu;
static volatile fio_estado_t s_est;
static volatile int s_saida;           // 0 Pioneer se houver, 1 só alto-falante, 2 só Pioneer
static volatile int s_gnd;             // fio encostado ao GND (17 ou 18), só enquanto procura
static char s_nome[40], s_versao[12];
static volatile uint32_t s_fpos;       // atualização da plaquinha: até onde ela recebeu
static volatile int s_fsit;
static volatile uint32_t s_fconta;
static uint16_t s_num = 1;
static uint32_t s_esperas;
static EXT_RAM_BSS_ATTR fio_t s_f;

// aparelhos Bluetooth vistos pela plaquinha
static EXT_RAM_BSS_ATTR aparelho_t s_ap[16];
static volatile int s_ap_n, s_ap_sit, s_ap_faltam;
static volatile unsigned s_ap_v = 1;
static uint8_t s_ped[50];              // ordem por confirmar: pedido, ordem, ...
static volatile int s_ped_n;           // tamanho; 0 = nenhuma
static uint8_t s_ped_num;

bool lig_ha(void) { return s_viu && esp_timer_get_time() - s_viu < 500000; }
bool lig_pronta(void) { return lig_ha() && (s_est.flags & 3) == 3; }   // para os avisos: não olha à escolha da música
bool lig_ativa(void) { return lig_pronta() && s_saida != 1; }
bool lig_espera(void) { return s_saida == 2 && !lig_ativa(); }
bool lig_bluetooth(void) { return lig_ha() && (s_est.flags & 1); }
const char *lig_nome(void) { return s_nome; }
const char *lig_versao(void) { return lig_ha() ? s_versao : ""; }
int lig_gnd(void) { return s_gnd; }
void lig_saida(int i) { s_saida = i; }

// espera por lugar na plaquinha: é ela que marca o ritmo, por isso os relógios nunca se afastam
bool lig_bloco(const int16_t *pcm)
{
    static uint8_t o[FIO_MAX + 7];
    static int64_t ult;
    int64_t t0 = esp_timer_get_time();
    while (true) {
        if (!lig_pronta()) return false;
        int64_t a = esp_timer_get_time();
        uint16_t voo = s_num - 1 - s_est.ultimo;
        if (!(s_est.flags & 4)) { if (a - ult > 15000) break; }
        else if (voo > 64) { s_num = s_est.ultimo + 1; continue; }   // uma das placas reiniciou
        else if (voo < s_est.livres) break;
        if (a - t0 > 400000) { s_esperas++; return false; }
        vTaskDelay(1);
    }
    uint8_t n[2] = {s_num, s_num >> 8};
    s_num++;
    ult = esp_timer_get_time();
    uart_write_bytes(PORTA, o, fio_montar(o, FIO_SOM, n, 2, pcm, FIO_BLOCO));
    return true;
}

bool bts_sabe(void)
{
    int a, b;
    return lig_ha() && sscanf(s_versao, "%d.%d", &a, &b) == 2 && a * 100 + b >= 5;
}
int bts_estado(unsigned *v, int *sit) { *v = s_ap_v; *sit = s_ap_sit; return s_ap_n; }
bool bts_ler(int i, aparelho_t *a) { if (i < 0 || i >= s_ap_n) return false; *a = s_ap[i]; return true; }
static void ordem(uint8_t o, const void *d, int n)   // a tarefa dos fios manda e repete até a plaquinha responder
{
    s_ped_n = 0;
    if (!s_ped_num) s_ped_num = esp_random();
    s_ped[0] = ++s_ped_num;
    s_ped[1] = o;
    if (n) memcpy(s_ped + 2, d, n);
    s_ap_faltam = 10;
    s_ped_n = n + 2;
}
void bts_procurar(void) { s_ap_n = 0; s_ap_sit = BTS_PROCURA; s_ap_v++; ordem(1, NULL, 0); }
void bts_ligar(const aparelho_t *a)
{
    uint8_t d[46];
    memcpy(d, a->bda, 6);
    int n = snprintf((char *)d + 6, 40, "%s", a->nome);
    s_ap_sit = BTS_LIGAR;
    s_ap_v++;
    ordem(2, d, 6 + (n > 39 ? 39 : n) + 1);
}
static void ap_chegou(void)
{
    fio_ap_t q;
    memcpy(&q, s_f.d, sizeof q);
    s_f.d[s_f.tam - 1] = 0;
    if (q.pedido != s_ped_num) return;   // resposta a um pedido anterior
    s_ped_n = 0;
    bool mudou = q.sit != s_ap_sit;
    s_ap_sit = q.sit;
    if (q.total && q.i < 16 && q.i < q.total) {
        aparelho_t a = {.sinal = q.rssi, .flags = q.flags};
        memcpy(a.bda, q.bda, 6);
        snprintf(a.nome, sizeof a.nome, "%s", (char *)s_f.d + sizeof q);
        if (memcmp(a.bda, s_ap[q.i].bda, 6) || a.flags != s_ap[q.i].flags || strcmp(a.nome, s_ap[q.i].nome)) { s_ap[q.i] = a; mudou = true; }
        if (q.i == s_ap_n) { s_ap[q.i] = a; s_ap_n++; mudou = true; }   // só cresce quando o anterior já chegou
    }
    if (mudou) s_ap_v++;
}

static bool esperar_feito(uint32_t antes, int ms)
{
    for (int k = 0; k < ms && s_fconta == antes; k += 5) vTaskDelay(pdMS_TO_TICKS(5));
    return s_fconta != antes;
}

// parte a parte, com resposta a cada uma. Vai devagar para o som não parar: a plaquinha apaga e grava a flash pelo meio
bool lig_atualizar(const uint8_t *d, uint32_t n, volatile int *pct)
{
    static uint8_t o[FIO_MAX + 7];
    int falhas = 0;
    bool comecou = false;
    s_fsit = 0;
    for (uint32_t pos = 0;;) {
        uint32_t c = s_fconta;
        if (!lig_ha() && ++falhas > 20) return false;
        if (!comecou) uart_write_bytes(PORTA, o, fio_montar(o, FIO_NOVO, &n, 4, NULL, 0));
        else {
            uint32_t q = n - pos > FIO_PARTE_N ? FIO_PARTE_N : n - pos;   // q = 0: já foi tudo, a plaquinha está a conferir
            uart_write_bytes(PORTA, o, fio_montar(o, FIO_PARTE, &pos, 4, d + pos, q));
        }
        if (!esperar_feito(c, 1500)) { if (++falhas > 20) return false; continue; }
        if (s_fsit == 2) return false;
        if (s_fsit == 1 && comecou) return true;
        if (!comecou) { if (s_fpos) { if (++falhas > 20) return false; continue; } comecou = true; pos = 0; }
        else {
            if (s_fpos > n) return false;
            if (s_fpos != pos) falhas = 0;
            else if (pos < n && ++falhas > 20) return false;
            if (pos == n && ++falhas > 100) return false;
            pos = s_fpos;
        }
        *pct = (uint64_t)pos * 100 / n;
        vTaskDelay(pdMS_TO_TICKS(pos == n ? 300 : 50));
    }
}

void lig_reiniciar(void)
{
    uint8_t o[16], z = 1;
    uart_write_bytes(PORTA, o, fio_montar(o, FIO_REINICIAR, &z, 1, NULL, 0));
    uart_wait_tx_done(PORTA, pdMS_TO_TICKS(200));
}

static void textos(void)
{
    static uint8_t o[200], d[190];
    radio_t r;
    radio_estado(&r);
    d[0] = r.est == R_SEM_WIFI ? 1 : r.est == R_ERRO || r.est == R_FORMATO ? 2 : 0;
    int k = 1 + snprintf((char *)d + 1, 48, "%s", r.nome) + 1;
    int m = snprintf((char *)d + k, 96, "%s", r.musica);
    if (m > 95) m = 95;
    k += m + 1;
    uart_write_bytes(PORTA, o, fio_montar(o, FIO_TEXTO, d, k, NULL, 0));
}

static void escutar(int i)   // ouve no fio i, sem mandar nada
{
    for (int k = 0; k < 2; k++) {
        gpio_reset_pin(s_pino[k]);
        gpio_set_direction(s_pino[k], GPIO_MODE_INPUT);
        gpio_set_pull_mode(s_pino[k], GPIO_PULLUP_ONLY);
    }
    uart_set_pin(PORTA, UART_PIN_NO_CHANGE, s_pino[i], UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    gpio_set_pull_mode(s_pino[i], GPIO_PULLUP_ONLY);
    uart_flush_input(PORTA);
    s_f.fase = 0;
}

static void tarefa(void *x)
{
    const uart_config_t c = {.baud_rate = FIO_BAUD, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE,
                             .stop_bits = UART_STOP_BITS_1, .flow_ctrl = UART_HW_FLOWCTRL_DISABLE, .source_clk = UART_SCLK_DEFAULT};
    if (uart_driver_install(PORTA, 1024, 4096, 0, NULL, 0) != ESP_OK || uart_param_config(PORTA, &c) != ESP_OK) {
        ESP_LOGE(TAG, "a porta dos fios não abriu: a rádio fica sem Bluetooth");
        while (true) vTaskDelay(portMAX_DELAY);
    }
    uart_set_rx_timeout(PORTA, 2);
    static uint8_t b[128];
    int i = 0, baixo[2] = {0};
    int64_t mudou = 0, texto = 0, pedi = 0;
    bool ligada = false;
    uint8_t prox = 0, ant = 0;
    bool sei = false;
    escutar(0);
    while (true) {
        int n = uart_read_bytes(PORTA, b, 1, pdMS_TO_TICKS(10));
        size_t ha = 0;
        if (n == 1) { uart_get_buffered_data_len(PORTA, &ha); if (ha) n += uart_read_bytes(PORTA, b + 1, ha < sizeof b - 1 ? ha : sizeof b - 1, 0); }
        int64_t a = esp_timer_get_time();
        for (int k = 0; k < n; k++) {
            if (!fio_byte(&s_f, b[k])) continue;
            if (s_f.tipo == FIO_ESTADO && s_f.tam >= sizeof(fio_estado_t)) {
                fio_estado_t e;
                memcpy(&e, s_f.d, sizeof e);
                memcpy((void *)&s_est, &e, sizeof e);
                s_viu = a;
                s_gnd = 0;
                if (!ligada) {
                    ligada = true;
                    uart_set_pin(PORTA, s_pino[!i], UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
                    ESP_LOGI(TAG, "plaquinha encontrada: ouço no IO%d, falo no IO%d", s_pino[i], s_pino[!i]);
                }
                if (sei) {   // botões ▶| e |◀ do rádio do caminhão
                    int p = (int8_t)(e.prox - prox) - (int8_t)(e.ant - ant);
                    if (p) radio_mudar(p);
                }
                prox = e.prox; ant = e.ant; sei = true;
            } else if (s_f.tipo == FIO_FEITO && s_f.tam == 5) {
                uint32_t v;
                memcpy(&v, s_f.d, 4);
                s_fpos = v;
                s_fsit = s_f.d[4];
                s_fconta++;
            } else if (s_f.tipo == FIO_BTAP && s_f.tam > sizeof(fio_ap_t)) {
                ap_chegou();
            } else if (s_f.tipo == FIO_VERSAO && s_f.tam) {
                s_f.d[s_f.tam - 1] = 0;
                snprintf(s_versao, sizeof s_versao, "%s", (char *)s_f.d);
            } else if (s_f.tipo == FIO_NOME && s_f.tam) {
                s_f.d[s_f.tam - 1] = 0;
                snprintf(s_nome, sizeof s_nome, "%s", (char *)s_f.d);
            }
        }
        if (ligada) {
            if (a - s_viu > 2000000) {
                ESP_LOGW(TAG, "a plaquinha deixou de responder");
                ligada = sei = false;
                s_versao[0] = 0;
                escutar(i);
                mudou = a;
                baixo[0] = baixo[1] = 0;
            } else if (a - texto > 500000) { texto = a; textos(); }
            int np = s_ped_n;
            if (np && a - pedi > 300000) {
                uint8_t o[64];
                pedi = a;
                if (s_ap_faltam-- > 0) uart_write_bytes(PORTA, o, fio_montar(o, FIO_BT, s_ped, np, NULL, 0));
                else { s_ped_n = 0; s_ap_sit = BTS_FALHOU; s_ap_v++; }
            }
        } else {
            // teste dos fios: um fio encostado ao GND lê sempre 0
            for (int k = 0; k < 2; k++) baixo[k] = gpio_get_level(s_pino[k]) ? 0 : baixo[k] + 1;
            if (FIO_ACHA_GND) s_gnd = baixo[0] > 12 && baixo[1] <= 12 ? 17 : baixo[1] > 12 && baixo[0] <= 12 ? 18 : 0;
            if (a - mudou > 300000) { mudou = a; i = !i; escutar(i); }
        }
    }
}

static void calar(void)   // antes de reiniciar: nada pendente nos fios quando o programa voltar a arrancar
{
    uart_disable_tx_intr(PORTA);
    uart_disable_rx_intr(PORTA);
}

void lig_iniciar(void)
{
    esp_register_shutdown_handler(calar);
    s_saida = num_ler("saida", 0);
    xTaskCreatePinnedToCoreWithCaps(tarefa, "rd_fios", 4096, NULL, 7, NULL, 1, MALLOC_CAP_SPIRAM);
}

void lig_diz(char *o, size_t n)
{
    snprintf(o, n, "%s%s, estragados %u/%lu, esperas %lu", lig_ha() ? "ligada" : "não há", lig_ativa() ? ", som a sair" : "",
             s_est.erros, (unsigned long)s_f.erros, (unsigned long)s_esperas);
}
