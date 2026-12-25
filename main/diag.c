// GuardBox - registo dos reinícios. Ver diag.h.
#include "diag.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_private/panic_internal.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

#include "config.h"

static const char *TAG = "diag";

#define MAGIC 0x47424431u   // "GBD1"
#define N_REG 5

// sobrevive a um reinício (não a um corte de corrente)
typedef struct {
    uint32_t magic, seg, livre, bloco;   // tempo ligado; memória interna: mínimo livre e maior bloco
    int64_t utc;
    uint32_t atualizacao;                // = MAGIC se o reinício foi pedido pela atualização
    uint32_t falha;                      // = MAGIC se a rotina de falha preencheu o resto
    uint32_t endereco;
    char tarefa[16], texto[96];
} vivo_t;
static RTC_NOINIT_ATTR vivo_t s_v;

typedef struct {
    int64_t utc;
    uint32_t seg, livre, bloco, endereco;
    uint8_t motivo, _r[3];
    char versao[12], tarefa[16], texto[96];
} reg_t;
typedef struct { uint32_t magic, n, total; reg_t r[N_REG]; } hist_t;   // r[0] = o mais recente
static hist_t s_h;

static void copiar(char *d, const char *o, size_t n)   // sem a biblioteca: corre durante a falha
{
    size_t i = 0;
    for (; o && o[i] && i < n - 1; i++) d[i] = o[i];
    d[i] = 0;
}

// a rotina de falha do ESP-IDF passa primeiro por aqui (-Wl,--wrap)
void __real_esp_panic_handler(panic_info_t *info);
void __wrap_esp_panic_handler(panic_info_t *info)
{
    if (s_v.falha != MAGIC) {            // só a primeira falha
        s_v.falha = MAGIC;
        s_v.endereco = (uint32_t)(uintptr_t)info->addr;
        TaskHandle_t t = xTaskGetCurrentTaskHandleForCore(info->core);
        copiar(s_v.tarefa, t ? pcTaskGetName(t) : "", sizeof s_v.tarefa);
        copiar(s_v.texto, g_panic_abort && g_panic_abort_details ? g_panic_abort_details : info->reason, sizeof s_v.texto);
    }
    __real_esp_panic_handler(info);
}

static const char *nome(int m)
{
    switch (m) {
        case ESP_RST_SW:        return "Wi-Fi perdeu o chip";   // só a biblioteca do Wi-Fi o faz sem avisar
        case ESP_RST_PANIC:     return "falha do programa";
        case ESP_RST_INT_WDT:
        case ESP_RST_TASK_WDT:
        case ESP_RST_WDT:       return "programa parado";
        case ESP_RST_BROWNOUT:  return "corrente fraca";
        case ESP_RST_PWR_GLITCH: return "pico na corrente";
        case ESP_RST_CPU_LOCKUP: return "processador bloqueado";
        case ESP_RST_EXT:       return "botão de reinício";
        case ESP_RST_USB:       return "pela porta USB";
        default:                return "motivo desconhecido";
    }
}

void diag_iniciar(void)
{
    int m = esp_reset_reason();
    bool vale = s_v.magic == MAGIC && m != ESP_RST_POWERON;
    bool pedido = vale && s_v.atualizacao == MAGIC && m == ESP_RST_SW;
    nvs_handle_t h;
    if (nvs_open("diag", NVS_READWRITE, &h) == ESP_OK) {
        size_t n = sizeof s_h;
        if (nvs_get_blob(h, "hist", &s_h, &n) != ESP_OK || n != sizeof s_h || s_h.magic != MAGIC || s_h.n > N_REG) {
            memset(&s_h, 0, sizeof s_h);
            s_h.magic = MAGIC;
        }
        // vindo de uma versão sem este registo não há dados: só conta se vale
        if (vale && !pedido) {
            memmove(&s_h.r[1], &s_h.r[0], sizeof(reg_t) * (N_REG - 1));
            reg_t *r = &s_h.r[0];
            memset(r, 0, sizeof *r);
            r->motivo = (uint8_t)m;
            r->utc = s_v.utc;
            r->seg = s_v.seg;
            r->livre = s_v.livre;
            r->bloco = s_v.bloco;
            if (s_v.falha == MAGIC) {
                r->endereco = s_v.endereco;
                s_v.tarefa[sizeof s_v.tarefa - 1] = s_v.texto[sizeof s_v.texto - 1] = 0;
                strcpy(r->tarefa, s_v.tarefa);
                strcpy(r->texto, s_v.texto);
            }
            if (s_h.n < N_REG) s_h.n++;
            s_h.total++;
            nvs_set_blob(h, "hist", &s_h, sizeof s_h);
            nvs_commit(h);
            ESP_LOGW(TAG, "reiniciou: %s (%d) apos %u s, tarefa %s, 0x%08x, %s", nome(m), m, (unsigned)r->seg,
                     r->tarefa, (unsigned)r->endereco, r->texto);
        }
        nvs_close(h);
    }
    memset(&s_v, 0, sizeof s_v);
    s_v.magic = MAGIC;
}

void diag_marcar_atualizacao(void) { s_v.atualizacao = MAGIC; }

void diag_passo(int64_t utc)
{
    s_v.seg = (uint32_t)(esp_timer_get_time() / 1000000);
    if (utc > 0) s_v.utc = utc;
    s_v.livre = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    s_v.bloco = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
}

int diag_texto(char *b, size_t n)
{
    size_t k = 0;
    b[0] = 0;
    if (!s_h.n) snprintf(b, n, "Nenhum");
    for (uint32_t i = 0; i < s_h.n && i < 2 && k < n; i++) {
        const reg_t *r = &s_h.r[i];
        char quando[16] = "--:--";
        if (r->utc > 0) {
            int s = (int)(((config_hora_local(r->utc) % 86400) + 86400) % 86400);
            snprintf(quando, sizeof quando, "%02d:%02d", s / 3600, s / 60 % 60);
        }
        k += snprintf(b + k, n - k, "%s%s  %s, ligado %u min, mem %u/%u KB", i ? "\n" : "", quando, nome(r->motivo),
                      (unsigned)(r->seg / 60), (unsigned)(r->livre / 1024), (unsigned)(r->bloco / 1024));
        if (k < n && (r->endereco || r->texto[0]))
            k += snprintf(b + k, n - k, "\n    %s 0x%08x %.60s", r->tarefa, (unsigned)r->endereco, r->texto);
    }
    return (int)s_h.total;
}
