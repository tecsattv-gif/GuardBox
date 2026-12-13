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
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "wifi.h"

static const char *TAG = "ota";

#define URL_ULTIMA  "https://api.github.com/repos/tecsattv-gif/GuardBox/releases/latest"
#define URL_BIN     "https://github.com/tecsattv-gif/GuardBox/releases/download/%s/guardbox.bin"

static const char *s_atual = "0.0.0";
static volatile ota_estado_t s_estado = OTA_PARADO;
static volatile bool s_pedido_verificar = false;
static volatile bool s_aceite = false;
static volatile int s_prog = 0;
static char s_tag[32] = "";
static char s_erro[64] = "";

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

static bool ler_ultima_versao(char *tag, size_t n)
{
    esp_http_client_config_t cfg = {
        .url = URL_ULTIMA,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 15000,
        .buffer_size = 4096,
        .buffer_size_tx = 1024,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    esp_http_client_set_header(c, "User-Agent", "GuardBox");
    esp_http_client_set_header(c, "Accept", "application/vnd.github+json");
    bool ok = false;
    if (esp_http_client_open(c, 0) == ESP_OK) {
        esp_http_client_fetch_headers(c);
        int st = esp_http_client_get_status_code(c);
        const int max = 64 * 1024;
        char *buf = malloc(max);
        int len = 0, r;
        while (buf && (r = esp_http_client_read(c, buf + len, max - 1 - len)) > 0) len += r;
        if (buf) {
            buf[len] = 0;
            if (st == 200) {
                cJSON *j = cJSON_Parse(buf);
                cJSON *t = j ? cJSON_GetObjectItem(j, "tag_name") : NULL;
                if (cJSON_IsString(t)) {
                    strncpy(tag, t->valuestring, n - 1);
                    tag[n - 1] = 0;
                    ok = true;
                }
                cJSON_Delete(j);
            } else {
                ESP_LOGW(TAG, "GitHub respondeu %d", st);
            }
            free(buf);
        }
    }
    esp_http_client_cleanup(c);
    return ok;
}

static void verificar(void)
{
    s_estado = OTA_A_VERIFICAR;
    char tag[32];
    if (!ler_ultima_versao(tag, sizeof tag)) {
        snprintf(s_erro, sizeof s_erro, "Sem resposta do GitHub");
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

static void instalar(void)
{
    char url[160];
    snprintf(url, sizeof url, URL_BIN, s_tag);
    ESP_LOGI(TAG, "a descarregar %s", url);
    s_estado = OTA_A_DESCARREGAR;
    s_prog = 0;

    esp_http_client_config_t http = {
        .url = url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 30000,
        .buffer_size = 4096,
        .buffer_size_tx = 2048,      // o GitHub redireciona para um endereço comprido
        .keep_alive_enable = true,
        .max_redirection_count = 5,
    };
    esp_https_ota_config_t cfg = {.http_config = &http};
    esp_https_ota_handle_t h = NULL;
    esp_err_t e = esp_https_ota_begin(&cfg, &h);
    if (e != ESP_OK) goto falhou;
    int total = esp_https_ota_get_image_size(h);
    while ((e = esp_https_ota_perform(h)) == ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
        int lido = esp_https_ota_get_image_len_read(h);
        if (total > 0) s_prog = lido * 100 / total;
    }
    if (e != ESP_OK || !esp_https_ota_is_complete_data_received(h)) {
        esp_https_ota_abort(h);
        goto falhou;
    }
    e = esp_https_ota_finish(h);
    if (e != ESP_OK) goto falhou;
    s_prog = 100;
    ESP_LOGI(TAG, "atualizacao instalada (%s) - a reiniciar", s_tag);
    vTaskDelay(pdMS_TO_TICKS(1500));
    esp_restart();
    return;
falhou:
    ESP_LOGE(TAG, "atualizacao falhou: %s", esp_err_to_name(e));
    snprintf(s_erro, sizeof s_erro, "Falhou: %s", esp_err_to_name(e));
    s_estado = OTA_ERRO;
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
    if (s_estado == OTA_DISPONIVEL) return;
    s_pedido_verificar = true;
    s_estado = OTA_A_VERIFICAR;
}

void ota_aceitar(void) { s_aceite = true; }

void ota_recusar(void)
{
    s_aceite = false;
    s_estado = OTA_PARADO;   // não insiste até ao próximo arranque ou verificação manual
}

ota_estado_t ota_estado(void) { return s_estado; }
const char *ota_versao_nova(void) { return s_tag; }
int ota_progresso(void) { return s_prog; }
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
