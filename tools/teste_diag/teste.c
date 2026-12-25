#include <assert.h>
#include <stdio.h>
#include "../../main/diag.c"
static int motivo; static int64_t us; static char nv[4000]; static size_t nn;
bool g_panic_abort; char *g_panic_abort_details;
esp_reset_reason_t esp_reset_reason(void) { return motivo; }
int64_t esp_timer_get_time(void) { return us; }
int64_t config_hora_local(int64_t u) { return u; }
int nvs_get_blob(int h, const char *k, void *p, size_t *n) { (void)h; (void)k; if (!nn || *n < nn) return 1; memcpy(p, nv, nn); *n = nn; return 0; }
int nvs_set_blob(int h, const char *k, const void *p, size_t n) { (void)h; (void)k; memcpy(nv, p, n); nn = n; return 0; }
static int reais; void __real_esp_panic_handler(panic_info_t *i) { (void)i; reais++; }
static char b[420];
static int liga(int m) { motivo = m; memset(&s_h, 0, sizeof s_h); diag_iniciar(); int n = diag_texto(b, sizeof b); return n; }
int main(void)
{
    memset(&s_v, 0xA5, sizeof s_v);                       // lixo ao ligar a corrente
    assert(liga(ESP_RST_POWERON) == 0 && !strcmp(b, "Nenhum"));
    memset(&s_v, 0xA5, sizeof s_v); assert(liga(ESP_RST_SW) == 0);   // vindo de uma versão sem registo
    us = 25 * 60 * 1000000LL; diag_passo(1798206480);     // 25/12/2026 13:48
    diag_marcar_atualizacao(); assert(liga(ESP_RST_SW) == 0);
    diag_passo(1798206480); assert(liga(ESP_RST_SW) == 1); puts(b); assert(strstr(b, "13:48  Wi-Fi perdeu o chip, ligado 25 min, mem 41/30 KB"));
    diag_passo(0); g_panic_abort = true; g_panic_abort_details = "assert failed: transport_drv_sta_tx transport_drv.c:290 (copy_buff)";
    panic_info_t i = {0, "Abort", (void *)0x4FF01234}; __wrap_esp_panic_handler(&i); i.addr = 0; __wrap_esp_panic_handler(&i); assert(reais == 2);
    assert(liga(ESP_RST_PANIC) == 2); puts(b); assert(strstr(b, "0x4ff01234 assert failed: transport_drv_sta_tx") && strstr(b, "radar_net") && !strncmp(b, "--:--", 5));
    char g[300]; memset(g, 'x', 299); g[299] = 0; g_panic_abort_details = g; __wrap_esp_panic_handler(&i); assert(liga(ESP_RST_PANIC) == 3);
    for (int k = 0; k < 20; k++) { diag_passo(1798206480); liga(ESP_RST_BROWNOUT); } assert(diag_texto(b, sizeof b) == 23 && s_h.n == N_REG);
    diag_passo(1798206480); assert(liga(ESP_RST_POWERON) == 23);      // desligar a corrente não conta, mas guarda os anteriores
    puts("tudo certo"); return 0;
}
