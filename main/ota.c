// GuardBox - atualização automática pelo Wi-Fi.
// Vê a última versão publicada em github.com/tecsattv-gif/GuardBox/releases e,
// se for mais nova, pergunta no ecrã. Só instala depois de o utilizador aceitar.
#include "ota.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "wifi.h"
#include "net.h"
#include "ponte.h"
#include "diag.h"

static const char *TAG = "ota";

#define URL_ULTIMA  "https://api.github.com/repos/tecsattv-gif/GuardBox/releases/latest"
#define URL_BIN     "https://github.com/tecsattv-gif/GuardBox/releases/download/%s/guardbox.bin"

static const char *s_atual = "0.0.0";
static volatile ota_estado_t s_estado = OTA_PARADO;
static volatile bool s_pedido_verificar = false;
static volatile bool s_aceite = false;
static volatile int s_prog = 0;
static char s_tag[32] = "";
static char s_erro[96] = "";
// 0.8.25: descarga que continua de onde parou
#define MAX_SEM_AVANCO 8          // tentativas seguidas sem avançar 32 KB antes de desistir
#define PARADA_US (45 * 1000000LL)   // sem dados durante este tempo: refaz a ligação
#define MIN_RETOMA 4096
static size_t s_lido = 0;         // já gravado na outra área de programa...
static char s_lido_tag[32] = "";  // ...desta versão
static volatile int s_tentativa = 0;
// 0.8.31: em andamento não se pergunta nem se reinicia. Entre 5 e 8 km/h fica como estava
// (parado, o GPS pode marcar 5 ou 6); sem sinal (túnel) também: quem ia a andar, continua a andar.
#define REINICIO_PARADO_US (10 * 1000000LL)   // arrancou e parou: 10 s parado antes de reiniciar
static volatile bool s_andando = false;
static volatile uint32_t s_parou_ms = 0;      // quando parou depois de andar (0 = não andou)

static void versao_num(const char *v, int out[3])
{
    out[0] = out[1] = out[2] = 0;
    if (*v == 'v' || *v == 'V') v++;
    sscanf(v, "%d.%d.%d", &out[0], &out[1], &out[2]);
}

static bool mais_nova(const char *a, const char *b)   // a > b ?
{
    int x[3], y[3];
    versao_num(a, x);
    versao_num(b, y);
    for (int i = 0; i < 3; i++) {
        if (x[i] != y[i]) return x[i] > y[i];
    }
    return false;
}

static int ler_ultima_versao(char *tag, size_t n)   // código HTTP; 200 = tag preenchida
{
    // pelo Wi-Fi próprio ou pelo da ponte (net_http escolhe)
    char *buf = NULL;
    int st = net_http("GET", URL_ULTIMA, NULL, &buf, NULL, 64 * 1024);
    if (st == 200 && buf) {
        cJSON *j = cJSON_Parse(buf);
        cJSON *t = j ? cJSON_GetObjectItem(j, "tag_name") : NULL;
        if (cJSON_IsString(t)) {
            strncpy(tag, t->valuestring, n - 1);
            tag[n - 1] = 0;
        } else {
            st = -1;
        }
        cJSON_Delete(j);
    } else {
        ESP_LOGW(TAG, "GitHub respondeu %d", st);
    }
    free(buf);
    return st;
}

// ---- descarga pela ponte: os pedaços vão direto para a outra área de programa
typedef struct {
    esp_ota_handle_t h;
    size_t lido;
    long long total;
    bool erro;
} ota_ponte_t;

static bool ota_pedaco(void *ctx, const uint8_t *d, size_t n)
{
    ota_ponte_t *o = ctx;
    if (esp_ota_write(o->h, d, n) != ESP_OK) { o->erro = true; return false; }
    o->lido += n;
    if (o->total <= 0) {
        // o tamanho chega na primeira linha RSL; até lá mostra pelo menos movimento
        s_prog = o->lido / 30000 > 95 ? 95 : (int)(o->lido / 30000);
    } else {
        s_prog = (int)(o->lido * 100 / o->total);
    }
    return true;
}

static esp_err_t instalar_pela_ponte(const char *url)
{
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    if (!part) return ESP_ERR_NOT_FOUND;
    ota_ponte_t o = {0};
    esp_err_t e = esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &o.h);
    if (e != ESP_OK) return e;
    o.total = -1;
    long long tam = -1;
    int st = ponte_http("GET", url, NULL, ota_pedaco, &o, &tam);
    if (st != 200 || o.erro) {
        esp_ota_abort(o.h);
        return o.erro ? ESP_ERR_OTA_VALIDATE_FAILED : ESP_FAIL;
    }
    e = esp_ota_end(o.h);                 // confirma a imagem (SHA-256)
    if (e != ESP_OK) return e;
    return esp_ota_set_boot_partition(part);
}

static void verificar(void)
{
    s_estado = OTA_A_VERIFICAR;
    char tag[32];
    int st = -1;
    for (int i = 0; i < 3 && st != 200 && st != 403 && st != 429; i++) {
        if (i) vTaskDelay(pdMS_TO_TICKS(5000));
        st = ler_ultima_versao(tag, sizeof tag);
    }
    if (st != 200) {
        if (st == 403 || st == 429) snprintf(s_erro, sizeof s_erro, "GitHub ocupado: tente daqui a 1 hora");
        else if (st > 0) snprintf(s_erro, sizeof s_erro, "O GitHub respondeu com erro %d", st);
        else snprintf(s_erro, sizeof s_erro, "Sem internet: veja o hotspot do telefone");
        s_estado = OTA_ERRO;
        return;
    }
    ESP_LOGI(TAG, "versao publicada: %s, esta: %s", tag, s_atual);
    if (mais_nova(tag, s_atual)) {
        strncpy(s_tag, tag, sizeof s_tag - 1);
        s_aceite = false;
        s_estado = OTA_DISPONIVEL;
    } else {
        s_estado = OTA_EM_DIA;
    }
}

// Uma tentativa pelo Wi-Fi da placa, a continuar de s_lido.
static esp_err_t descarregar(const char *url)
{
    if (s_lido < MIN_RETOMA) s_lido = 0;
    esp_http_client_config_t http = {
        .url = url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 15000,
        .buffer_size = 4096,
        .buffer_size_tx = 2048,      // o GitHub redireciona para um endereço comprido
        .keep_alive_enable = true,
        .max_redirection_count = 5,
    };
    esp_https_ota_config_t cfg = {
        .http_config = &http,
        .ota_resumption = s_lido > 0,
        .ota_image_bytes_written = s_lido,
    };
    esp_https_ota_handle_t h = NULL;
    esp_err_t e = esp_https_ota_begin(&cfg, &h);
    if (e != ESP_OK) return e;
    // 206 = o servidor continua do meio; senão a biblioteca recomeçou do princípio
    if (esp_https_ota_get_status_code(h) != 206) s_lido = 0;
    int resto = esp_https_ota_get_image_size(h);
    size_t total = resto > 0 ? s_lido + resto : 0;
    int64_t mexeu = esp_timer_get_time();
    while ((e = esp_https_ota_perform(h)) == ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
        int n = esp_https_ota_get_image_len_read(h);
        if (n > 0 && (size_t)n != s_lido) {
            s_lido = n;
            mexeu = esp_timer_get_time();
        } else if (esp_timer_get_time() - mexeu > PARADA_US) {
            e = ESP_ERR_TIMEOUT;     // ligado, mas não chega nada
            break;
        }
        if (total > 0) s_prog = (int)((uint64_t)s_lido * 100 / total);
    }
    if (e == ESP_OK && !esp_https_ota_is_complete_data_received(h)) e = ESP_FAIL;
    if (e != ESP_OK) {
        esp_https_ota_abort(h);
        return e;
    }
    e = esp_https_ota_finish(h);     // confirma a imagem inteira (SHA-256) antes de a usar
    s_lido = 0;                      // instalada, ou estragada: da próxima começa do princípio
    return e;
}

void ota_movimento(bool gps_ok, float kmh)
{
    if (!gps_ok) return;
    if (kmh >= 8) s_andando = true;
    else if (kmh < 5 && s_andando) {
        uint32_t ms = (uint32_t)(esp_timer_get_time() / 1000);
        s_parou_ms = ms ? ms : 1;
        s_andando = false;
    }
}

bool ota_parado(void) { return !s_andando; }

static bool pode_reiniciar(void)
{
    if (s_andando) return false;
    uint32_t p = s_parou_ms;
    return p == 0 || (uint32_t)(esp_timer_get_time() / 1000) - p >= REINICIO_PARADO_US / 1000;
}

static void instalar(void)
{
    char url[160];
    snprintf(url, sizeof url, URL_BIN, s_tag);
    ESP_LOGI(TAG, "a descarregar %s", url);
    if (strcmp(s_lido_tag, s_tag)) {
        s_lido = 0;
        strcpy(s_lido_tag, s_tag);
    }
    s_tentativa = 1;
    if (!s_lido) s_prog = 0;
    s_estado = OTA_A_DESCARREGAR;
    esp_err_t e = ESP_FAIL;
    int sem_avanco = 0, estragadas = 0;
    size_t melhor = s_lido;          // até onde já se chegou
    while (true) {
        if (wifi_proprio_ligado()) {
            e = descarregar(url);
        } else if (wifi_estado() == WIFI_LIGADO) {
            s_lido = 0;              // a ponte não sabe continuar do meio
            e = instalar_pela_ponte(url);
        } else {
            e = ESP_ERR_TIMEOUT;     // o Wi-Fi caiu: espera que volte
        }
        if (e == ESP_OK) break;
        ESP_LOGW(TAG, "tentativa %d: %s aos %u bytes", s_tentativa, esp_err_to_name(e), (unsigned)s_lido);
        if (e == ESP_ERR_OTA_VALIDATE_FAILED) {
            if (++estragadas >= 2) break;
            melhor = 0;
        }
        if (s_lido >= melhor + 32 * 1024) {
            melhor = s_lido;
            sem_avanco = 0;
        } else sem_avanco++;
        if (sem_avanco >= MAX_SEM_AVANCO) break;
        s_tentativa++;
        vTaskDelay(pdMS_TO_TICKS(3000));
        for (int i = 0; i < 20 && wifi_estado() != WIFI_LIGADO; i++) vTaskDelay(pdMS_TO_TICKS(1000));
    }
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "atualizacao falhou: %s", esp_err_to_name(e));
        if (s_lido) snprintf(s_erro, sizeof s_erro, "Parou em %d%%. Toque em Procurar para continuar", s_prog);
        else snprintf(s_erro, sizeof s_erro, "Falhou: %s", esp_err_to_name(e));
        s_estado = OTA_ERRO;
        return;
    }
    s_prog = 100;
    // 0.8.3: a ponte já não é mandada atualizar aqui (ao reiniciar, a placa
    // fazia logo pedidos à internet e a ponte ficava sem memória). A versão
    // nova pede-lho 90 s depois de arrancar (ponte_auto_atualizar).
    s_estado = OTA_PRONTA;
    while (!pode_reiniciar()) vTaskDelay(pdMS_TO_TICKS(500));
    ESP_LOGI(TAG, "atualizacao instalada (%s) - a reiniciar", s_tag);
    vTaskDelay(pdMS_TO_TICKS(1500));
    diag_marcar_atualizacao();
    esp_restart();
}

static void ota_task(void *arg)
{
    (void)arg;
    TickType_t ultima = 0;
    bool primeira = true;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        if (wifi_estado() != WIFI_LIGADO) continue;
        if (s_estado == OTA_DISPONIVEL && s_aceite) {
            instalar();
            continue;
        }
        bool hora = primeira || (xTaskGetTickCount() - ultima) > pdMS_TO_TICKS(6 * 3600 * 1000UL);
        if ((s_pedido_verificar || hora) && s_estado != OTA_DISPONIVEL) {
            s_pedido_verificar = false;
            primeira = false;
            ultima = xTaskGetTickCount();
            vTaskDelay(pdMS_TO_TICKS(3000));   // deixa a ligação estabilizar
            verificar();
        }
    }
}

void ota_iniciar(const char *versao_atual)
{
    s_atual = versao_atual;
    xTaskCreate(ota_task, "ota", 8192, NULL, 4, NULL);
}

void ota_verificar_agora(void)
{
    if (s_estado == OTA_DISPONIVEL || s_estado == OTA_A_DESCARREGAR || s_estado == OTA_PRONTA) return;
    s_pedido_verificar = true;
    s_estado = OTA_A_VERIFICAR;
}

void ota_aceitar(void) { s_aceite = true; }
bool ota_aceite(void) { return s_aceite; }

void ota_recusar(void)
{
    s_aceite = false;
    s_estado = OTA_PARADO;   // não insiste até ao próximo arranque ou verificação manual
}

ota_estado_t ota_estado(void) { return s_estado; }
const char *ota_versao_nova(void) { return s_tag; }
int ota_progresso(void) { return s_prog; }
int ota_tentativa(void) { return s_tentativa; }
const char *ota_erro(void) { return s_erro; }

void ota_marcar_valida(void)
{
    const esp_partition_t *p = esp_ota_get_running_partition();
    esp_ota_img_states_t st;
    if (esp_ota_get_state_partition(p, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
        esp_ota_mark_app_valid_cancel_rollback();
        ESP_LOGI(TAG, "versao nova arrancou bem - confirmada");
    }
}
