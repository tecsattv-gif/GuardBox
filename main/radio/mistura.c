// Som para o Bluetooth (ESP32 dos fios): a música e, por cima dela, os avisos do GuardBox.
// O alto-falante da placa não depende disto: audio.c toca lá os avisos como sempre tocou, e só depois passa aqui uma cópia.
#include "comum.h"
#include "fio.h"
#include "../audio.h"
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#define AV_N (44100 * 16)          // 16 s de avisos à espera, mono
static int16_t *s_av;
static volatile uint32_t s_e, s_l; // só a tarefa do som dos avisos escreve em s_e; s_l muda com o cadeado
static SemaphoreHandle_t s_mx;
static volatile int64_t s_ult;     // último bloco mandado (us)

// da tarefa de audio.c: guarda e volta logo, nunca espera
void mist_aviso(const int16_t *s, size_t n, int canais, int taxa)
{
    if (!s_av || !lig_ativa() || taxa < 8000 || !n) return;
    uint32_t passo = ((uint64_t)taxa << 16) / 44100, e = s_e;
    for (uint64_t p = 0; (p >> 16) + 1 < n; p += passo) {
        if (e - s_l >= AV_N) break;
        size_t i = p >> 16;
        int32_t f = p & 0xFFFF, a = s[i * canais], b = s[(i + 1) * canais];
        s_av[e++ % AV_N] = a + (int32_t)(((int64_t)(b - a) * f) >> 16);
    }
    s_e = e;
}

void mist_bloco(int16_t *pcm)
{
    static float g = 1;            // a música desce a 1/4 enquanto há aviso e mais 0,3 s
    static int resto;
    if (!s_mx) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    uint32_t l = s_l;
    for (int i = 0; i < FIO_FR; i++) {
        int32_t a = 0;
        if (l != s_e) { a = s_av[l++ % AV_N]; resto = 13230; }
        else if (resto) resto--;
        float alvo = resto ? 0.25f : 1;
        g += (alvo - g) * 0.0015f; // cerca de 15 ms
        for (int c = 0; c < 2; c++) {
            int32_t v = (int32_t)(pcm[i * 2 + c] * g) + a * 9 / 10;
            pcm[i * 2 + c] = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
        }
    }
    s_l = l;
    s_ult = esp_timer_get_time();
    bool foi = lig_bloco(pcm);
    if (!foi && !lig_ativa()) s_l = s_e;   // o Bluetooth caiu: um aviso velho não sai mais tarde
    xSemaphoreGive(s_mx);
}

// com a rádio parada ninguém manda blocos: aqui manda-se só o aviso
static void tarefa(void *x)
{
    static int16_t b[FIO_FR * 2];
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(20));
        if (s_l == s_e) continue;
        if (!lig_ativa()) { xSemaphoreTake(s_mx, portMAX_DELAY); s_l = s_e; xSemaphoreGive(s_mx); continue; }
        if (esp_timer_get_time() - s_ult < 150000) continue;
        for (int cauda = 40; cauda > 0 && lig_ativa() ;) {
            if (s_l == s_e) cauda--;
            memset(b, 0, sizeof b);
            mist_bloco(b);
        }
    }
}

void mist_iniciar(void)
{
    s_av = heap_caps_malloc(AV_N * sizeof *s_av, MALLOC_CAP_SPIRAM);
    s_mx = xSemaphoreCreateMutex();
    if (!s_av || !s_mx) return;
    xTaskCreatePinnedToCore(tarefa, "rd_aviso", 3072, NULL, 6, NULL, 1);
    audio_copiar_avisos(mist_aviso);
}
