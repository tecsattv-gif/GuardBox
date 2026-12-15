// Bluetooth clássico: apresenta-se ao rádio do caminhão como um telefone e manda-lhe som (A2DP).
#include "comum.h"
#include "util.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "esp_a2dp_api.h"
#include "esp_avrc_api.h"
#include "esp_bt.h"
#include "esp_bt_device.h"
#include "esp_bt_main.h"
#include "esp_check.h"
#include "esp_gap_bt_api.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#define TAG "bt"

typedef struct { uint8_t bda[6]; char nome[40]; int rssi; bool som; } ap_t;
static ap_t s_ap[16];
static int s_nap;
static SemaphoreHandle_t s_mx;
static bool s_procurar;
static volatile bool s_lig, s_a_ligar, s_guardar;
static volatile int64_t s_lig_em, s_tent_em, s_parou_em, s_pedido_em;
static int16_t s_seno[50];

bool bt_ligado(void) { return s_lig; }

// ------------------------------------------------------------ som
// sem música: 1 bipe = sem Wi-Fi, 2 = a rádio não responde, 3 = erro no som (de 3 em 3 s)
static void bipes(int16_t *o, int fr, int n)
{
    static uint32_t t;
    for (int i = 0; i < fr; i++, t = (t + 1) % (44100 * 3)) {
        int k = t / 13230, d = t % 13230;          // um bipe a cada 0,3 s
        int32_t v = 0;
        if (k < n && d < 5292) {                   // 0,12 s cada
            int env = d < 441 ? d : d > 5292 - 441 ? 5292 - d : 441;
            v = s_seno[d % 50] * env / 441;
        }
        o[i * 2] = o[i * 2 + 1] = v;
    }
}

static int32_t dar_som(uint8_t *b, int32_t n)
{
    if (!b || n <= 0) return 0;
    size_t k = radio_ler_pcm(b, n);
    if (k < (size_t)n) {
        memset(b + k, 0, n - k);
        int s = g_sit;
        if (!k && s != SIT_OK) bipes((int16_t *)b, n / 4, s);
    }
    return n;
}

// ------------------------------------------------------------ eventos
static void a2d_cb(esp_a2d_cb_event_t ev, esp_a2d_cb_param_t *p)
{
    if (ev == ESP_A2D_CONNECTION_STATE_EVT) {
        int e = p->conn_stat.state;
        if (e == ESP_A2D_CONNECTION_STATE_CONNECTED) {
            ESP_LOGI(TAG, "LIGADO ao rádio " ESP_BD_ADDR_STR, ESP_BD_ADDR_HEX(p->conn_stat.remote_bda));
            s_lig = true;
            s_a_ligar = false;
            s_lig_em = esp_timer_get_time();
            s_parou_em = 0;
            if (!g_cfg.tem_bda || memcmp(g_cfg.bda, p->conn_stat.remote_bda, 6)) {
                memcpy(g_cfg.bda, p->conn_stat.remote_bda, 6);
                g_cfg.tem_bda = true;
                s_guardar = true;   // gravado pela tarefa (esta tem pouca pilha)
            }
        } else if (e == ESP_A2D_CONNECTION_STATE_DISCONNECTED) {
            ESP_LOGW(TAG, "desligado do rádio do caminhão");
            s_lig = s_a_ligar = false;
            g_tocando = false;
            s_tent_em = esp_timer_get_time();
            esp_bt_gap_set_scan_mode(ESP_BT_CONNECTABLE, ESP_BT_GENERAL_DISCOVERABLE);
        }
    } else if (ev == ESP_A2D_AUDIO_STATE_EVT) {
        bool t = p->audio_stat.state == ESP_A2D_AUDIO_STATE_STARTED;
        ESP_LOGI(TAG, "som %s", t ? "a sair" : "parado pelo rádio");
        if (!t && g_tocando) s_parou_em = esp_timer_get_time();
        if (t) s_parou_em = 0;
        g_tocando = t;
    } else if (ev == ESP_A2D_MEDIA_CTRL_ACK_EVT) {
        bool ok = p->media_ctrl_stat.status == ESP_A2D_MEDIA_CTRL_ACK_SUCCESS;
        if (p->media_ctrl_stat.cmd == ESP_A2D_MEDIA_CTRL_CHECK_SRC_RDY && ok && !g_tocando)
            esp_a2d_media_ctrl(ESP_A2D_MEDIA_CTRL_START);
        else if (!ok) ESP_LOGW(TAG, "o rádio ainda não aceita som (%d)", p->media_ctrl_stat.status);
    }
}

static void tg_cb(esp_avrc_tg_cb_event_t ev, esp_avrc_tg_cb_param_t *p)
{
    if (ev != ESP_AVRC_TG_PASSTHROUGH_CMD_EVT || p->psth_cmd.key_state != ESP_AVRC_PT_CMD_STATE_PRESSED) return;
    int k = p->psth_cmd.key_code;
    ESP_LOGI(TAG, "botão do rádio: 0x%02x", k);
    if (k == ESP_AVRC_PT_CMD_PLAY) { s_parou_em = 0; s_pedido_em = 0; }
    else if ((k == ESP_AVRC_PT_CMD_PAUSE || k == ESP_AVRC_PT_CMD_STOP) && g_tocando) esp_a2d_media_ctrl(ESP_A2D_MEDIA_CTRL_SUSPEND);
}

static void ct_cb(esp_avrc_ct_cb_event_t ev, esp_avrc_ct_cb_param_t *p) { (void)ev; (void)p; }

static void visto(esp_bt_gap_cb_param_t *p)
{
    ap_t a = {.rssi = -127};
    memcpy(a.bda, p->disc_res.bda, 6);
    for (int i = 0; i < p->disc_res.num_prop; i++) {
        esp_bt_gap_dev_prop_t *q = &p->disc_res.prop[i];
        if (q->type == ESP_BT_GAP_DEV_PROP_RSSI) a.rssi = *(int8_t *)q->val;
        else if (q->type == ESP_BT_GAP_DEV_PROP_COD) {
            uint32_t c = *(uint32_t *)q->val;
            a.som = esp_bt_gap_get_cod_major_dev(c) == ESP_BT_COD_MAJOR_DEV_AV || (esp_bt_gap_get_cod_srvc(c) & ESP_BT_COD_SRVC_RENDERING);
        } else if (q->type == ESP_BT_GAP_DEV_PROP_BDNAME && q->len > 0) {
            int n = q->len < (int)sizeof a.nome - 1 ? q->len : (int)sizeof a.nome - 1;
            memcpy(a.nome, q->val, n);
        } else if (q->type == ESP_BT_GAP_DEV_PROP_EIR && !a.nome[0]) {
            uint8_t n = 0, *t = esp_bt_gap_resolve_eir_data(q->val, ESP_BT_EIR_TYPE_CMPL_LOCAL_NAME, &n);
            if (!t) t = esp_bt_gap_resolve_eir_data(q->val, ESP_BT_EIR_TYPE_SHORT_LOCAL_NAME, &n);
            if (t) { if (n > sizeof a.nome - 1) n = sizeof a.nome - 1; memcpy(a.nome, t, n); }
        }
    }
    xSemaphoreTake(s_mx, portMAX_DELAY);
    int i = 0;
    while (i < s_nap && memcmp(s_ap[i].bda, a.bda, 6)) i++;
    if (i < 16) {
        if (i == s_nap) { s_ap[i] = a; s_nap++; ESP_LOGI(TAG, "visto: %s (%d dBm)", a.nome[0] ? a.nome : "sem nome", a.rssi); }
        else { s_ap[i].rssi = a.rssi; s_ap[i].som |= a.som; if (a.nome[0]) strcpy(s_ap[i].nome, a.nome); }
    }
    xSemaphoreGive(s_mx);
}

static void gap_cb(esp_bt_gap_cb_event_t ev, esp_bt_gap_cb_param_t *p)
{
    switch (ev) {
    case ESP_BT_GAP_DISC_RES_EVT: visto(p); break;
    case ESP_BT_GAP_AUTH_CMPL_EVT:
        if (p->auth_cmpl.stat == ESP_BT_STATUS_SUCCESS) ESP_LOGI(TAG, "emparelhado com %s", (char *)p->auth_cmpl.device_name);
        else ESP_LOGW(TAG, "emparelhamento falhou (%d)", p->auth_cmpl.stat);
        break;
    case ESP_BT_GAP_PIN_REQ_EVT: {
        esp_bt_pin_code_t c = {'0', '0', '0', '0'};
        ESP_LOGI(TAG, "o rádio pede PIN: a responder 0000");
        if (p->pin_req.min_16_digit) { memset(c, '0', 16); esp_bt_gap_pin_reply(p->pin_req.bda, true, 16, c); }
        else esp_bt_gap_pin_reply(p->pin_req.bda, true, 4, c);
        break;
    }
    case ESP_BT_GAP_CFM_REQ_EVT:
        ESP_LOGI(TAG, "código mostrado no rádio: %06lu (aceite; confirme no rádio)", (unsigned long)p->cfm_req.num_val);
        esp_bt_gap_ssp_confirm_reply(p->cfm_req.bda, true);
        break;
    default: break;
    }
}

static void tarefa(void *x)
{
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        int64_t a = esp_timer_get_time();
        if (s_guardar) { s_guardar = false; cfg_guardar(); }
        if (s_procurar) {
            static int64_t ult = -20000000;
            if (a - ult > 14000000) { ult = a; esp_bt_gap_start_discovery(ESP_BT_INQ_MODE_GENERAL_INQUIRY, 8, 0); }
            continue;
        }
        if (s_lig) {
            // pede para tocar; se o rádio parou (mudou de fonte), espera 15 s antes de tentar outra vez
            if (!g_tocando && a - s_lig_em > 2000000 && a - s_pedido_em > 3000000 && (!s_parou_em || a - s_parou_em > 15000000)) {
                s_pedido_em = a;
                esp_a2d_media_ctrl(ESP_A2D_MEDIA_CTRL_CHECK_SRC_RDY);
            }
        } else if (g_cfg.tem_bda) {
            if (s_a_ligar && a - s_tent_em > 30000000) s_a_ligar = false;
            if (!s_a_ligar && a - s_tent_em > 10000000) {
                s_tent_em = a;
                s_a_ligar = true;
                ESP_LOGI(TAG, "a ligar ao rádio do caminhão...");
                esp_a2d_source_connect(g_cfg.bda);
            }
        }
    }
}

size_t bt_lista_json(char *o, size_t max)
{
    size_t k = snprintf(o, max, "[");
    xSemaphoreTake(s_mx, portMAX_DELAY);
    for (int i = 0; i < s_nap && k + 150 < max; i++) {
        char n[84];
        json_txt(s_ap[i].nome, n, sizeof n);
        k += snprintf(o + k, max - k, "%s{\"m\":\"" ESP_BD_ADDR_STR "\",\"n\":\"%s\",\"r\":%d,\"s\":%d}", i ? "," : "",
                      ESP_BD_ADDR_HEX(s_ap[i].bda), n, s_ap[i].rssi, s_ap[i].som);
    }
    xSemaphoreGive(s_mx);
    return k + snprintf(o + k, max - k, "]");
}

void bt_iniciar(bool procurar)
{
    s_procurar = procurar;
    s_mx = xSemaphoreCreateMutex();
    for (int i = 0; i < 50; i++) s_seno[i] = (int16_t)(5000 * sinf(6.2831853f * i / 50));
    esp_bt_controller_mem_release(ESP_BT_MODE_BLE);
    esp_bt_controller_config_t c = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_bt_controller_init(&c));
    ESP_ERROR_CHECK(esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT));
    esp_bluedroid_config_t b = BT_BLUEDROID_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_bluedroid_init_with_cfg(&b));
    ESP_ERROR_CHECK(esp_bluedroid_enable());
    esp_bt_gap_register_callback(gap_cb);
    esp_bt_gap_set_device_name(NOME_BT);
    // apresenta-se como telemóvel: muitos rádios só procuram telefones
    esp_bt_cod_t cod = {.major = ESP_BT_COD_MAJOR_DEV_PHONE, .minor = 3, .service = ESP_BT_COD_SRVC_AUDIO | ESP_BT_COD_SRVC_CAPTURING};
    esp_bt_gap_set_cod(cod, ESP_BT_INIT_COD);
    esp_bt_sp_param_t sp = ESP_BT_SP_IOCAP_MODE;
    esp_bt_io_cap_t io = ESP_BT_IO_CAP_IO;
    esp_bt_gap_set_security_param(sp, &io, sizeof(uint8_t));
    esp_bt_pin_code_t pin = {0};
    esp_bt_gap_set_pin(ESP_BT_PIN_TYPE_VARIABLE, 0, pin);
    if (!procurar) {
        esp_avrc_ct_init();
        esp_avrc_ct_register_callback(ct_cb);
        esp_avrc_tg_init();
        esp_avrc_tg_register_callback(tg_cb);
        esp_avrc_psth_bit_mask_t m = {0};
        esp_avrc_psth_bit_mask_operation(ESP_AVRC_BIT_MASK_OP_SET, &m, ESP_AVRC_PT_CMD_PLAY);
        esp_avrc_psth_bit_mask_operation(ESP_AVRC_BIT_MASK_OP_SET, &m, ESP_AVRC_PT_CMD_PAUSE);
        esp_avrc_psth_bit_mask_operation(ESP_AVRC_BIT_MASK_OP_SET, &m, ESP_AVRC_PT_CMD_STOP);
        esp_avrc_tg_set_psth_cmd_filter(ESP_AVRC_PSTH_FILTER_SUPPORTED_CMD, &m);
        esp_a2d_register_callback(a2d_cb);
        esp_a2d_source_register_data_callback(dar_som);
        ESP_ERROR_CHECK(esp_a2d_source_init());
        esp_bt_gap_set_scan_mode(ESP_BT_CONNECTABLE, ESP_BT_GENERAL_DISCOVERABLE);
        ESP_LOGI(TAG, "visível como \"%s\"", NOME_BT);
    }
    xTaskCreate(tarefa, "bt_ctl", 4096, NULL, 4, NULL);
}
