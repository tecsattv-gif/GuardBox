// GuardBox - som pelo codec ES8311 (I2C 0x18 no barramento do toque) e I2S.
// O amplificador NS4150 liga-se pelo GPIO11.
#include "audio.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "board_p4.h"
#include "config.h"
#include "sdcard.h"

static const char *TAG = "audio";

extern const uint8_t bip_wav_start[] asm("_binary_bip_wav_start");
extern const uint8_t bip_wav_end[] asm("_binary_bip_wav_end");

#define ES8311_ADDR 0x18
#define MAX_PEDACOS 6

typedef struct {
    int n;                 // 0 = bipe
    char nome[MAX_PEDACOS][32];
} pedido_t;

static i2c_master_dev_handle_t s_codec;
static i2s_chan_handle_t s_tx;
static QueueHandle_t s_fila;
static int s_taxa = 0;
static bool s_ok = false;
static SemaphoreHandle_t s_saida;          // quem está a escrever no I2S: um aviso ou a música
static volatile bool s_avisando;
static volatile int64_t s_musica;          // último bloco de música no alto-falante (us)
static bool s_amp;
static audio_copia_t s_copia;
static char s_vozes[96] = "";   // pasta das vozes no cartão ("" = nenhuma)
static int s_voz_pasta = -1;    // config.voz para a qual a pasta foi escolhida
static bool s_voz_sd = false;   // havia cartão quando a pasta foi escolhida

// ------------------------------------------------------------ codec
static esp_err_t es_w(uint8_t reg, uint8_t val)
{
    uint8_t b[2] = {reg, val};
    return i2c_master_transmit(s_codec, b, 2, 100);
}

static esp_err_t es8311_iniciar(void)
{
    i2c_master_bus_handle_t bus = board_p4_i2c_bus();
    if (!bus) return ESP_ERR_INVALID_STATE;
    if (i2c_master_probe(bus, ES8311_ADDR, 100) != ESP_OK) {
        ESP_LOGE(TAG, "ES8311 nao responde no I2C (0x18)");
        return ESP_ERR_NOT_FOUND;
    }
    i2c_device_config_t dc = {.dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = ES8311_ADDR, .scl_speed_hz = 100000};
    esp_err_t e = i2c_master_bus_add_device(bus, &dc, &s_codec);
    if (e != ESP_OK) return e;

    // reset e modo escravo (o P4 gera MCLK/BCLK/LRCK)
    es_w(0x00, 0x1F);
    vTaskDelay(pdMS_TO_TICKS(20));
    es_w(0x00, 0x00);
    es_w(0x00, 0x80);
    // relógios: MCLK do pino, MCLK = 256 x fs (qualquer taxa)
    es_w(0x01, 0x3F);
    es_w(0x02, 0x00);   // pre_div 1, mult x1
    es_w(0x03, 0x10);   // fs single speed, adc osr
    es_w(0x04, 0x10);   // dac osr
    es_w(0x05, 0x00);   // adc/dac div 1
    es_w(0x06, 0x03);   // bclk = mclk/4
    es_w(0x07, 0x00);   // lrck = mclk/256
    es_w(0x08, 0xFF);
    // formato I2S 16 bits
    es_w(0x09, 0x0C);
    es_w(0x0A, 0x0C);
    // alimentação e saída do DAC
    es_w(0x0B, 0x00);
    es_w(0x0C, 0x00);
    es_w(0x10, 0x1F);
    es_w(0x11, 0x7F);
    es_w(0x0D, 0x01);
    es_w(0x0E, 0x02);
    es_w(0x12, 0x00);
    es_w(0x13, 0x10);
    es_w(0x1C, 0x6A);
    es_w(0x37, 0x08);
    es_w(0x32, 0xBF);   // volume do DAC 0 dB (o volume do GuardBox é aplicado nas amostras)
    es_w(0x31, 0x00);   // sem mudo
    return ESP_OK;
}

// ------------------------------------------------------------ I2S
static esp_err_t i2s_iniciar(int taxa)
{
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    cc.auto_clear = true;
    cc.dma_desc_num = 6;
    cc.dma_frame_num = 480;   // 65 ms: a música não falha e o aviso não se atrasa
    esp_err_t e = i2s_new_channel(&cc, &s_tx, NULL);
    if (e != ESP_OK) return e;
    i2s_std_config_t sc = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(taxa),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = BOARD_P4_I2S_MCLK,
            .bclk = BOARD_P4_I2S_BCLK,
            .ws = BOARD_P4_I2S_LRCK,
            .dout = BOARD_P4_I2S_DOUT,
            .din = I2S_GPIO_UNUSED,
        },
    };
    sc.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    e = i2s_channel_init_std_mode(s_tx, &sc);
    if (e != ESP_OK) return e;
    s_taxa = taxa;
    return i2s_channel_enable(s_tx);
}

static void mudar_taxa(int taxa)
{
    if (taxa == s_taxa || taxa <= 0) return;
    i2s_channel_disable(s_tx);
    i2s_std_clk_config_t c = I2S_STD_CLK_DEFAULT_CONFIG(taxa);
    c.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    i2s_channel_reconfig_std_clock(s_tx, &c);
    i2s_channel_enable(s_tx);
    s_taxa = taxa;
}

static void amp(bool on) { s_amp = on; gpio_set_level(BOARD_P4_AMP_PA_EN, on ? 1 : 0); }

// ------------------------------------------------------------ WAV
typedef struct {
    int taxa, canais, bits;
    const uint8_t *dados;
    size_t n;
} wav_t;

static bool wav_ler(const uint8_t *b, size_t len, wav_t *w)
{
    if (len < 44 || memcmp(b, "RIFF", 4) || memcmp(b + 8, "WAVE", 4)) return false;
    size_t p = 12;
    w->taxa = 0;
    w->dados = NULL;
    while (p + 8 <= len) {
        uint32_t tam = b[p + 4] | (b[p + 5] << 8) | (b[p + 6] << 16) | ((uint32_t)b[p + 7] << 24);
        if (!memcmp(b + p, "fmt ", 4) && p + 24 <= len) {
            int fmt = b[p + 8] | (b[p + 9] << 8);
            w->canais = b[p + 10] | (b[p + 11] << 8);
            w->taxa = b[p + 12] | (b[p + 13] << 8) | (b[p + 14] << 16);
            w->bits = b[p + 22] | (b[p + 23] << 8);
            if (fmt != 1 && fmt != 0xFFFE) return false;
        } else if (!memcmp(b + p, "data", 4)) {
            w->dados = b + p + 8;
            w->n = tam;
            if (p + 8 + w->n > len) w->n = len - p - 8;
            break;
        }
        p += 8 + tam + (tam & 1);
    }
    return w->dados && w->taxa > 0 && w->bits == 16 && (w->canais == 1 || w->canais == 2);
}

static void tocar_wav(const uint8_t *b, size_t len)
{
    wav_t w;
    if (!wav_ler(b, len, &w)) {
        ESP_LOGW(TAG, "WAV invalido (so PCM 16 bits)");
        return;
    }
    if (s_copia) s_copia((const int16_t *)w.dados, w.n / (2 * w.canais), w.canais, w.taxa);
    mudar_taxa(w.taxa);
    int vol = g_cfg.volume;   // 0..100
    int32_t ganho = vol * vol * 65536 / 10000;   // curva mais natural
    const int16_t *s = (const int16_t *)w.dados;
    size_t frames = w.n / (2 * w.canais);
    int16_t buf[512];
    size_t i = 0;
    while (i < frames) {
        int k = 0;
        while (k < 512 && i < frames) {
            int32_t l = s[i * w.canais];
            int32_t r = w.canais == 2 ? s[i * 2 + 1] : l;
            buf[k++] = (int16_t)((l * ganho) >> 16);
            buf[k++] = (int16_t)((r * ganho) >> 16);
            i++;
        }
        size_t esc;
        i2s_channel_write(s_tx, buf, k * 2, &esc, pdMS_TO_TICKS(1000));
    }
    // um pouco de silêncio no fim para não cortar a última sílaba
    memset(buf, 0, sizeof buf);
    size_t esc;
    for (int z = 0; z < 4; z++) i2s_channel_write(s_tx, buf, sizeof buf, &esc, pdMS_TO_TICKS(200));
}

static void tocar_bip(void) { tocar_wav(bip_wav_start, bip_wav_end - bip_wav_start); }

static bool tocar_arquivo(const char *nome)
{
    if (!s_vozes[0]) return false;
    char cam[160];
    snprintf(cam, sizeof cam, "%s/%s.wav", s_vozes, nome);
    FILE *f = fopen(cam, "rb");
    if (!f) {
        ESP_LOGW(TAG, "falta %s", cam);
        return false;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 44 || n > 4 * 1024 * 1024) {
        fclose(f);
        return false;
    }
    uint8_t *b = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
    if (!b) {
        fclose(f);
        return false;
    }
    size_t lidos = fread(b, 1, n, f);
    fclose(f);
    tocar_wav(b, lidos);
    free(b);
    return true;
}

// procura a pasta das vozes: /sdcard/vozes/<feminina_X|masculina_Y> ou /sdcard/GuardBox_vozes/...
static void escolher_pasta(void)
{
    s_voz_pasta = g_cfg.voz;
    s_voz_sd = sdcard_montado();
    s_vozes[0] = 0;
    if (!sdcard_montado()) return;
    static const char *raizes[] = {SDCARD_RAIZ "/vozes", SDCARD_RAIZ "/GuardBox_vozes", SDCARD_RAIZ "/GuardBox_vozes/GuardBox_vozes"};
    const char *quero = g_cfg.voz == 1 ? "masculina" : "feminina";
    char alternativa[96] = "";
    for (int r = 0; r < 3 && !s_vozes[0]; r++) {
        DIR *d = opendir(raizes[r]);
        if (!d) continue;
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (e->d_name[0] == '.') continue;
            char cam[96];
            snprintf(cam, sizeof cam, "%s/%.40s", raizes[r], e->d_name);
            struct stat st;
            if (stat(cam, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
            if (strncasecmp(e->d_name, quero, strlen(quero)) == 0) {
                strncpy(s_vozes, cam, sizeof s_vozes - 1);
                break;
            }
            if (!alternativa[0]) strncpy(alternativa, cam, sizeof alternativa - 1);
        }
        closedir(d);
        // ficheiros soltos diretamente em /sdcard/vozes
        if (!s_vozes[0] && !alternativa[0]) {
            char t[120];
            snprintf(t, sizeof t, "%s/radar_fixo.wav", raizes[r]);
            struct stat st;
            if (stat(t, &st) == 0) strncpy(alternativa, raizes[r], sizeof alternativa - 1);
        }
    }
    if (!s_vozes[0] && alternativa[0]) strncpy(s_vozes, alternativa, sizeof s_vozes - 1);
    ESP_LOGI(TAG, "vozes: %s", s_vozes[0] ? s_vozes : "(nenhuma no cartao - so bipe)");
}

static void tarefa(void *arg)
{
    (void)arg;
    pedido_t p;
    while (true) {
        if (xQueueReceive(s_fila, &p, portMAX_DELAY) != pdTRUE) continue;
        if (g_cfg.aviso_modo == AVISO_MUDO || g_cfg.volume == 0) continue;
        if (s_voz_pasta != g_cfg.voz || s_voz_sd != sdcard_montado()) escolher_pasta();
        // a música larga o I2S em poucos ms; se não largar em meio segundo, o aviso sai na mesma
        s_avisando = true;
        bool meu = xSemaphoreTake(s_saida, pdMS_TO_TICKS(500)) == pdTRUE;
        amp(true);
        bool falou = false;
        if (p.n > 0 && g_cfg.aviso_modo == AVISO_VOZ) {
            for (int i = 0; i < p.n; i++) falou |= tocar_arquivo(p.nome[i]);
        }
        if (!falou) tocar_bip();
        // desliga o amplificador se não houver mais nada na fila (evita chiado)
        if (uxQueueMessagesWaiting(s_fila) == 0) {
            vTaskDelay(pdMS_TO_TICKS(150));
            if (uxQueueMessagesWaiting(s_fila) == 0) { amp(false); s_avisando = false; }
        }
        if (meu) xSemaphoreGive(s_saida);
    }
}

void audio_iniciar(void)
{
    gpio_config_t g = {.pin_bit_mask = 1ULL << BOARD_P4_AMP_PA_EN, .mode = GPIO_MODE_OUTPUT};
    gpio_config(&g);
    amp(false);
    if (i2s_iniciar(44100) != ESP_OK) {
        ESP_LOGE(TAG, "I2S falhou");
        return;
    }
    if (es8311_iniciar() != ESP_OK) {
        ESP_LOGE(TAG, "codec ES8311 falhou");
        return;
    }
    s_fila = xQueueCreate(8, sizeof(pedido_t));
    s_saida = xSemaphoreCreateMutex();
    escolher_pasta();
    xTaskCreate(tarefa, "audio", 6144, NULL, 6, NULL);
    s_ok = true;
    ESP_LOGI(TAG, "som pronto");
}

void audio_bip(void)
{
    if (!s_ok) return;
    pedido_t p = {.n = 0};
    xQueueSend(s_fila, &p, 0);
}

void audio_falar(const char *const *pedacos, int n)
{
    if (!s_ok) return;
    pedido_t p = {0};
    for (int i = 0; i < n && p.n < MAX_PEDACOS; i++) {
        if (!pedacos[i]) continue;
        strncpy(p.nome[p.n], pedacos[i], sizeof p.nome[0] - 1);
        p.n++;
    }
    xQueueSend(s_fila, &p, 0);
}

void audio_falar1(const char *pedaco) { audio_falar(&pedaco, 1); }

// ------------------------------------------------------------ música da rádio
static void gastar(size_t q)   // o tempo que q quadros duram
{
    static int64_t fim;
    int64_t a = esp_timer_get_time();
    if (fim < a - 100000) fim = a;
    fim += (int64_t)q * 1000000 / 44100;
    if (fim > a + 1000) vTaskDelay(pdMS_TO_TICKS((fim - a) / 1000));
}
void audio_musica(const int16_t *lr, size_t q)
{
    if (!s_ok || !lr || s_avisando || xSemaphoreTake(s_saida, pdMS_TO_TICKS(50)) != pdTRUE) { gastar(q); return; }
    if (!s_avisando) {
        mudar_taxa(44100);
        if (!s_amp) amp(true);
        size_t esc;
        i2s_channel_write(s_tx, lr, q * 4, &esc, pdMS_TO_TICKS(200));
        s_musica = esp_timer_get_time();
    }
    xSemaphoreGive(s_saida);
}
void audio_musica_passo(void)
{
    if (!s_ok || !s_amp || s_avisando || esp_timer_get_time() - s_musica < 600000) return;
    if (xSemaphoreTake(s_saida, 0) != pdTRUE) return;
    if (!s_avisando) amp(false);
    xSemaphoreGive(s_saida);
}
void audio_copiar_avisos(audio_copia_t f) { s_copia = f; }

bool audio_tem_vozes(void) { return s_vozes[0] != 0; }
const char *audio_pasta_vozes(void) { return s_vozes; }
