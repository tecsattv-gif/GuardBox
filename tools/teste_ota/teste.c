#include <assert.h>
#include <stdio.h>
void diag_marcar_atualizacao(void) {}
#include "../../main/ota.c"
#define TOTAL 3474416
static uint8_t srv[TOTAL], fl[TOTAL];
static int64_t us; static bool reiniciou, sem_206, muda, sem_net, corrompe; static int cai_a_cada, ligacoes, wifi_volta;
static struct { size_t pos, ini; int st; bool fim; int estado; } o;
int64_t esp_timer_get_time(void) { return us; }
static int64_t para_em, parou_us; static float vel_t; static bool sem_gps;
void vTaskDelay(int ms) { us += ms * 1000LL; if (para_em) { bool p = us >= para_em; if (p && !parou_us) parou_us = us; ota_movimento(!sem_gps || p, sem_gps && !p ? 0 : p ? 0 : vel_t); } if (wifi_volta > 0) wifi_volta--; }
void esp_restart(void) { reiniciou = true; }
wifi_estado_t wifi_estado(void) { return wifi_volta ? WIFI_A_LIGAR : WIFI_LIGADO; }
bool wifi_proprio_ligado(void) { return !wifi_volta; }
int ponte_http(const char *m, const char *u, const char *c, ponte_dados_cb cb, void *x, long long *t) { (void)m;(void)u;(void)c;(void)cb;(void)x;(void)t; return -1; }
static int http_st = 200, http_n; static cJSON js = {"v9.9.9"};
int net_http(const char *m, const char *u, const char *c, char **r, size_t *l, size_t x) { (void)m;(void)u;(void)c;(void)l;(void)x; http_n++; *r = http_st > 0 ? calloc(1, 2) : NULL; return http_st; }
cJSON *cJSON_Parse(const char *s) { (void)s; return &js; } cJSON *cJSON_GetObjectItem(cJSON *j, const char *k) { (void)k; return j; } void cJSON_Delete(cJSON *j) { (void)j; }
esp_err_t esp_https_ota_begin(const esp_https_ota_config_t *c, esp_https_ota_handle_t *h) {
    ligacoes++; us += 1000000; if (sem_net) return ESP_FAIL;
    o.ini = o.pos = c->ota_resumption && !sem_206 ? c->ota_image_bytes_written : 0;
    o.st = c->ota_resumption && !sem_206 ? 206 : 200; o.estado = o.pos ? 2 : 0; o.fim = false; *h = &o; return ESP_OK; }
esp_err_t esp_https_ota_perform(esp_https_ota_handle_t h) { (void)h; o.estado = 1;
    if (muda && o.pos > 1000000) { us += 15000000; return ESP_ERR_HTTPS_OTA_IN_PROGRESS; }
    if (cai_a_cada && o.pos - o.ini >= (size_t)cai_a_cada) { if (ligacoes % 3 == 0) wifi_volta = 5; return ESP_FAIL; }
    if (o.pos == TOTAL) { o.fim = true; return ESP_OK; }
    size_t n = 1 + rand() % 4096; if (n > TOTAL - o.pos) n = TOTAL - o.pos;
    memcpy(fl + o.pos, srv + o.pos, n); o.pos += n; us += 20000; return ESP_ERR_HTTPS_OTA_IN_PROGRESS; }
esp_err_t esp_https_ota_finish(esp_https_ota_handle_t h) { (void)h; return corrompe || memcmp(srv, fl, TOTAL) ? ESP_ERR_OTA_VALIDATE_FAILED : ESP_OK; }
esp_err_t esp_https_ota_abort(esp_https_ota_handle_t h) { (void)h; return ESP_OK; }
int esp_https_ota_get_status_code(esp_https_ota_handle_t h) { (void)h; return o.st; }
int esp_https_ota_get_image_size(esp_https_ota_handle_t h) { (void)h; return TOTAL - o.ini; }
int esp_https_ota_get_image_len_read(esp_https_ota_handle_t h) { (void)h; return o.estado ? (int)o.pos : -1; }
bool esp_https_ota_is_complete_data_received(esp_https_ota_handle_t h) { (void)h; return o.fim; }
static void corre(const char *nome) { reiniciou = false; ligacoes = 0; instalar();
    printf("%-34s %s, %d ligacoes, %d%% %s\n", nome, reiniciou ? "instalou" : "desistiu", ligacoes, s_prog, reiniciou ? "" : s_erro); }
static void limpa(void) { memset(fl, 0xFF, TOTAL); s_lido = 0; cai_a_cada = 0; sem_206 = muda = sem_net = corrompe = false; wifi_volta = 0; strcpy(s_tag, "v9.9.9"); }
int main(void)
{
    for (int i = 0; i < TOTAL; i++) srv[i] = rand();
    limpa(); corre("sem falhas"); assert(reiniciou && ligacoes == 1);
    limpa(); cai_a_cada = 300000; corre("cai a cada 300 KB"); assert(reiniciou && ligacoes > 8 && ligacoes < 14);
    limpa(); cai_a_cada = 300000; sem_206 = true; corre("cai e o servidor nao continua"); assert(!reiniciou && ligacoes < 30);
    limpa(); cai_a_cada = 1000; corre("cai logo no inicio"); assert(!reiniciou);
    limpa(); muda = true; corre("fica calado"); assert(!reiniciou && s_lido > 1000000);
    muda = false; corre("  tocar outra vez: continua"); assert(reiniciou && o.ini > 1000000);
    limpa(); muda = true; corre("fica calado"); muda = false; strcpy(s_tag, "v9.9.10"); corre("  saiu outra versao: do zero"); assert(reiniciou && o.ini == 0);
    limpa(); sem_net = true; corre("sem internet"); assert(!reiniciou && ligacoes == MAX_SEM_AVANCO);
    limpa(); corrompe = true; corre("imagem estragada"); assert(!reiniciou && ligacoes == 2);
    // trava: a andar não reinicia; só 10 s depois de parar
    limpa(); us = 5000000; ota_movimento(true, 80); assert(!ota_parado()); para_em = us + 1800000000LL; vel_t = 80; parou_us = 0;
    corre("a andar: espera parar"); printf("  parou %lld s, reiniciou %lld s\n", (long long)parou_us/1000000, (long long)us/1000000); fflush(stdout); assert(reiniciou && parou_us && us - parou_us >= 9000000 && us - parou_us < 14000000);
    para_em = us + 900000000LL; parou_us = 0; sem_gps = true; ota_movimento(true, 80); ota_movimento(false, 0); assert(!ota_parado());
    limpa(); corre("tunel sem GPS: espera parar"); assert(reiniciou && parou_us && us >= para_em + 9000000);
    para_em = 0; sem_gps = false; ota_movimento(true, 6); assert(ota_parado());   // ruído do GPS parado
    ota_movimento(true, 9); ota_movimento(true, 6); assert(!ota_parado()); ota_movimento(true, 1); assert(ota_parado());
    s_estado = OTA_A_DESCARREGAR; ota_verificar_agora(); assert(s_estado == OTA_A_DESCARREGAR);
    s_estado = OTA_PRONTA; ota_verificar_agora(); assert(s_estado == OTA_PRONTA);
    http_n = 0; http_st = 200; verificar(); assert(s_estado == OTA_DISPONIVEL && http_n == 1);
    http_n = 0; http_st = 403; verificar(); assert(s_estado == OTA_ERRO && http_n == 1); puts(s_erro);
    http_n = 0; http_st = -1; verificar(); assert(s_estado == OTA_ERRO && http_n == 3); puts(s_erro);
    puts("tudo certo"); return 0;
}
