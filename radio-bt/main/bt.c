// Bluetooth clássico: apresenta-se ao rádio do caminhão como um telefone e manda-lhe som (A2DP).
#include "comum.h"
#include "util.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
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
#include "freertos/task.h"

#define TAG "bt"

static volatile bool s_lig, s_a_ligar, s_guardar;
static volatile int64_t s_lig_em, s_tent_em, s_parou_em, s_pedido_em;
static int16_t s_seno[50];

// Procura: alguns rádios (Pioneer) não procuram telefones, é preciso ir ter com eles.
typedef struct { uint8_t bda[6]; char nome[40]; int rssi; bool som, pedido; } ap_t;
static ap_t s_ap[16];

// visor do rádio do caminhão (patches/bt-avrc-titulo.patch no ESP-IDF)
extern char btc_avrc_titulo[96], btc_avrc_artista[96], btc_avrc_hist[200];
const char *bt_pedidos(void) { return btc_avrc_hist; }
static volatile bool s_reg_faixa;   // o rádio pediu aviso de faixa nova

void bt_titulos(const char *radio, const char *musica)
{
    snprintf(btc_avrc_titulo, sizeof btc_avrc_titulo, "%s", radio);
    snprintf(btc_avrc_artista, sizeof btc_avrc_artista, "%s", musica);
    if (s_reg_faixa) {   // pede ao rádio que leia os textos de novo
        s_reg_faixa = false;
        esp_avrc_rn_param_t p = {0};
        esp_avrc_tg_send_rn_rsp(ESP_AVRC_RN_TRACK_CHANGE, ESP_AVRC_RN_RSP_CHANGED, &p);
    }
}
static volatile int s_nap;
static volatile bool s_busca;         // procura a decorrer
static uint8_t s_alvo[6];             // a quem ligar
static volatile bool s_tem_alvo;
static volatile int s_falhas;
static volatile int64_t s_busca_fim;
static char s_nome_alvo[33];          // parte do nome escolhida na página ("" = Pioneer)
static volatile int s_lig_i = -1;     // aparelho da procura a que ligou (para guardar o nome)
static volatile bool s_gravar_vistos;

static bool e_o_alvo(const char *n)
{
    if (!n[0]) return false;
    return s_nome_alvo[0] ? strcasestr(n, s_nome_alvo) != NULL : nome_de_radio(n);
}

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
            btc_avrc_hist[0] = 0;
            s_lig = true;
            s_falhas = 0;
            memcpy(s_alvo, p->conn_stat.remote_bda, 6);
            s_tem_alvo = true;
            s_a_ligar = false;
            s_lig_em = esp_timer_get_time();
            s_parou_em = 0;
            s_lig_i = -1;
            for (int i = 0; i < s_nap; i++) if (!memcmp(s_ap[i].bda, p->conn_stat.remote_bda, 6)) s_lig_i = i;
            if (!g_cfg.tem_bda || memcmp(g_cfg.bda, p->conn_stat.remote_bda, 6)) {
                memcpy(g_cfg.bda, p->conn_stat.remote_bda, 6);
                g_cfg.tem_bda = true;
                s_guardar = true;   // gravado pela tarefa (esta tem pouca pilha)
            }
        } else if (e == ESP_A2D_CONNECTION_STATE_DISCONNECTED) {
            ESP_LOGW(TAG, "desligado do rádio do caminhão");
            if (!s_lig) s_falhas++;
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
    if (ev == ESP_AVRC_TG_REGISTER_NOTIFICATION_EVT) {
        esp_avrc_rn_param_t r = {0};
        ESP_LOGI(TAG, "o rádio pediu avisos do tipo %d", p->reg_ntf.event_id);
        if (p->reg_ntf.event_id == ESP_AVRC_RN_TRACK_CHANGE) {
            s_reg_faixa = true;
            esp_avrc_tg_send_rn_rsp(ESP_AVRC_RN_TRACK_CHANGE, ESP_AVRC_RN_RSP_INTERIM, &r);   // faixa escolhida (0)
        } else if (p->reg_ntf.event_id == ESP_AVRC_RN_PLAY_STATUS_CHANGE) {
            r.playback = ESP_AVRC_PLAYBACK_PLAYING;
            esp_avrc_tg_send_rn_rsp(ESP_AVRC_RN_PLAY_STATUS_CHANGE, ESP_AVRC_RN_RSP_INTERIM, &r);
        }
        return;
    }
    if (ev != ESP_AVRC_TG_PASSTHROUGH_CMD_EVT || p->psth_cmd.key_state != ESP_AVRC_PT_CMD_STATE_PRESSED) return;
    int k = p->psth_cmd.key_code;
    ESP_LOGI(TAG, "botão do rádio: 0x%02x", k);
    if (k == ESP_AVRC_PT_CMD_PLAY) { s_parou_em = 0; s_pedido_em = 0; }
    else if (k == ESP_AVRC_PT_CMD_FORWARD) radio_mudar(1);    // ▶| no rádio do caminhão: próxima rádio
    else if (k == ESP_AVRC_PT_CMD_BACKWARD) radio_mudar(-1);  // |◀: rádio anterior
    else if ((k == ESP_AVRC_PT_CMD_PAUSE || k == ESP_AVRC_PT_CMD_STOP) && g_tocando) esp_a2d_media_ctrl(ESP_A2D_MEDIA_CTRL_SUSPEND);
}

static void ct_cb(esp_avrc_ct_cb_event_t ev, esp_avrc_ct_cb_param_t *p) { (void)ev; (void)p; }

static void visto(esp_bt_gap_cb_param_t *p)   // corre sempre na mesma tarefa (BTC)
{
    ap_t a = {.rssi = -127};
    memcpy(a.bda, p->disc_res.bda, 6);
    for (int i = 0; i < p->disc_res.num_prop; i++) {
        esp_bt_gap_dev_prop_t *q = &p->disc_res.prop[i];
        if (q->type == ESP_BT_GAP_DEV_PROP_RSSI) a.rssi = *(int8_t *)q->val;
        else if (q->type == ESP_BT_GAP_DEV_PROP_COD) {
            uint32_t c;
            memcpy(&c, q->val, 4);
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
    int i = 0;
    while (i < s_nap && memcmp(s_ap[i].bda, a.bda, 6)) i++;
    if (i >= 16) return;
    if (i == s_nap) {
        s_ap[i] = a;
        s_nap = i + 1;
        ESP_LOGI(TAG, "visto %d: %s (%d dBm)%s", i + 1, a.nome[0] ? a.nome : "sem nome", a.rssi, a.som ? " [som]" : "");
    } else {
        if (a.rssi > -127) s_ap[i].rssi = a.rssi;
        s_ap[i].som |= a.som;
        if (a.nome[0]) strcpy(s_ap[i].nome, a.nome);
    }
}

bool bt_escolher(int n)   // número mostrado na procura
{
    if (n < 1 || n > s_nap) return false;
    esp_bt_gap_cancel_discovery();
    memcpy(s_alvo, s_ap[n - 1].bda, 6);
    s_falhas = 0;
    s_tent_em = 0;
    s_a_ligar = false;
    s_tem_alvo = true;
    return true;
}

void bt_esquecer(void)
{
    esp_bt_gap_remove_bond_device(g_cfg.bda);
    s_tem_alvo = false;
    s_nap = 0;
}

static void gap_cb(esp_bt_gap_cb_event_t ev, esp_bt_gap_cb_param_t *p)
{
    switch (ev) {
    case ESP_BT_GAP_DISC_RES_EVT: visto(p); break;
    case ESP_BT_GAP_DISC_STATE_CHANGED_EVT:
        if (p->disc_st_chg.state == ESP_BT_GAP_DISCOVERY_STOPPED) { s_busca = false; s_busca_fim = esp_timer_get_time(); s_gravar_vistos = true; }
        break;
    case ESP_BT_GAP_READ_REMOTE_NAME_EVT:
        if (p->read_rmt_name.stat == ESP_BT_STATUS_SUCCESS)
            for (int i = 0; i < s_nap; i++)
                if (!memcmp(s_ap[i].bda, p->read_rmt_name.bda, 6)) {
                    snprintf(s_ap[i].nome, sizeof s_ap[i].nome, "%.39s", (char *)p->read_rmt_name.rmt_name);
                    ESP_LOGI(TAG, "o aparelho %d chama-se %s", i + 1, s_ap[i].nome);
                    s_gravar_vistos = true;
                }
        break;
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
        ESP_LOGI(TAG, "CÓDIGO %06lu: escolha Y (sim) no rádio do caminhão", (unsigned long)p->cfm_req.num_val);
        esp_bt_gap_ssp_confirm_reply(p->cfm_req.bda, true);
        break;
    default: break;
    }
}

// sem rádio conhecido: procura 10 s, pede os nomes que faltam e liga ao Pioneer mais próximo
// (ou ao aparelho com o nome escolhido na página)
static void procurar(int64_t a)
{
    if (s_busca) return;
    if (!s_nap || a - s_busca_fim > 8000000) {
        if (s_nome_alvo[0]) ESP_LOGI(TAG, "a procurar o aparelho \"%s\"...", s_nome_alvo);
        else ESP_LOGI(TAG, "a procurar o rádio do caminhão...");
        for (int i = 0; i < s_nap; i++) s_ap[i].pedido = false;
        s_busca = true;
        if (esp_bt_gap_start_discovery(ESP_BT_INQ_MODE_GENERAL_INQUIRY, 8, 0) != ESP_OK) s_busca = false;
        return;
    }
    int m = -1;
    for (int i = 0; i < s_nap; i++) {
        if (e_o_alvo(s_ap[i].nome) && (m < 0 || s_ap[i].rssi > s_ap[m].rssi)) m = i;
    }
    if (m >= 0) {
        ESP_LOGI(TAG, "encontrei %s", s_ap[m].nome);
        bt_escolher(m + 1);
        return;
    }
    for (int i = 0; i < s_nap; i++)
        if ((s_ap[i].som || s_nome_alvo[0]) && !s_ap[i].nome[0] && !s_ap[i].pedido) {
            s_ap[i].pedido = true;
            esp_bt_gap_read_remote_name(s_ap[i].bda);
            s_busca_fim = a;   // dá tempo à resposta
            return;
        }
}

static void tarefa(void *x)
{
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        int64_t a = esp_timer_get_time();
        if (s_guardar) {
            s_guardar = false;
            cfg_guardar();
            int i = s_lig_i;
            if (i >= 0 && i < s_nap && s_ap[i].nome[0]) nvs_txt_gravar("bt_atual", s_ap[i].nome);
        }
        if (s_gravar_vistos && !s_busca) {   // nomes para a lista da página de configuração
            s_gravar_vistos = false;
            char v[300];
            size_t k = 0;
            v[0] = 0;
            for (int i = 0; i < s_nap; i++)
                if (s_ap[i].nome[0] && k + strlen(s_ap[i].nome) + 2 < sizeof v)
                    k += snprintf(v + k, sizeof v - k, "%s%s", k ? "\n" : "", s_ap[i].nome);
            if (k) nvs_txt_gravar("bt_vistos", v);
        }
        if (s_lig) {
            // pede para tocar; se o rádio parou (mudou de fonte), espera 15 s antes de tentar outra vez
            if (!g_tocando && a - s_lig_em > 2000000 && a - s_pedido_em > 3000000 && (!s_parou_em || a - s_parou_em > 15000000)) {
                s_pedido_em = a;
                esp_a2d_media_ctrl(ESP_A2D_MEDIA_CTRL_CHECK_SRC_RDY);
            }
        } else if (!s_tem_alvo) {
            procurar(a);
        } else if (s_falhas >= 4 && !g_cfg.tem_bda) {   // não deu: procurar de novo
            ESP_LOGW(TAG, "esse aparelho não aceitou; a procurar outra vez");
            s_tem_alvo = false;
            s_falhas = 0;
            s_nap = 0;
        } else {
            if (s_a_ligar && a - s_tent_em > 45000000) s_a_ligar = false;
            if (!s_a_ligar && (!s_tent_em || a - s_tent_em > 6000000)) {
                s_tent_em = a;
                s_a_ligar = true;
                ESP_LOGI(TAG, "a ligar ao rádio do caminhão...");
                esp_a2d_source_connect(s_alvo);
            }
        }
    }
}

void bt_iniciar(void)
{
    for (int i = 0; i < 50; i++) s_seno[i] = (int16_t)(5000 * sinf(6.2831853f * i / 50));
    if (g_cfg.tem_bda) { memcpy(s_alvo, g_cfg.bda, 6); s_tem_alvo = true; }
    nvs_txt_ler("bt_nome", s_nome_alvo, sizeof s_nome_alvo);
    esp_bt_controller_mem_release(ESP_BT_MODE_BLE);
    esp_bt_controller_config_t c = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_bt_controller_init(&c));
    ESP_ERROR_CHECK(esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT));
    esp_bluedroid_config_t b = BT_BLUEDROID_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_bluedroid_init_with_cfg(&b));
    ESP_ERROR_CHECK(esp_bluedroid_enable());
    esp_bt_gap_register_callback(gap_cb);
    if (!g_cfg.tem_bda) {   // aparelho esquecido na página: apaga os emparelhamentos antigos
        int n = esp_bt_gap_get_bond_device_num();
        if (n > 0) {
            esp_bd_addr_t *l = calloc(n, sizeof *l);
            if (l && esp_bt_gap_get_bond_device_list(&n, l) == ESP_OK)
                for (int i = 0; i < n; i++) esp_bt_gap_remove_bond_device(l[i]);
            free(l);
            ESP_LOGI(TAG, "esquecidos %d aparelhos emparelhados", n);
        }
    }
    esp_bt_gap_set_device_name(NOME_BT);
    // apresenta-se como telemóvel: muitos rádios só procuram telefones
    esp_bt_cod_t cod = {.major = ESP_BT_COD_MAJOR_DEV_PHONE, .minor = 3, .service = ESP_BT_COD_SRVC_AUDIO | ESP_BT_COD_SRVC_CAPTURING};
    esp_bt_gap_set_cod(cod, ESP_BT_INIT_COD);
    esp_bt_sp_param_t sp = ESP_BT_SP_IOCAP_MODE;
    esp_bt_io_cap_t io = ESP_BT_IO_CAP_IO;
    esp_bt_gap_set_security_param(sp, &io, sizeof(uint8_t));
    esp_bt_pin_code_t pin = {0};
    esp_bt_gap_set_pin(ESP_BT_PIN_TYPE_VARIABLE, 0, pin);
    {
        esp_avrc_ct_init();
        esp_avrc_ct_register_callback(ct_cb);
        esp_avrc_tg_init();
        esp_avrc_tg_register_callback(tg_cb);
        esp_avrc_psth_bit_mask_t m = {0};
        esp_avrc_psth_bit_mask_operation(ESP_AVRC_BIT_MASK_OP_SET, &m, ESP_AVRC_PT_CMD_PLAY);
        esp_avrc_psth_bit_mask_operation(ESP_AVRC_BIT_MASK_OP_SET, &m, ESP_AVRC_PT_CMD_PAUSE);
        esp_avrc_psth_bit_mask_operation(ESP_AVRC_BIT_MASK_OP_SET, &m, ESP_AVRC_PT_CMD_STOP);
        esp_avrc_psth_bit_mask_operation(ESP_AVRC_BIT_MASK_OP_SET, &m, ESP_AVRC_PT_CMD_FORWARD);
        esp_avrc_psth_bit_mask_operation(ESP_AVRC_BIT_MASK_OP_SET, &m, ESP_AVRC_PT_CMD_BACKWARD);
        esp_avrc_tg_set_psth_cmd_filter(ESP_AVRC_PSTH_FILTER_SUPPORTED_CMD, &m);
        esp_avrc_rn_evt_cap_mask_t ev = {0};
        esp_avrc_rn_evt_bit_mask_operation(ESP_AVRC_BIT_MASK_OP_SET, &ev, ESP_AVRC_RN_TRACK_CHANGE);
        esp_avrc_rn_evt_bit_mask_operation(ESP_AVRC_BIT_MASK_OP_SET, &ev, ESP_AVRC_RN_PLAY_STATUS_CHANGE);
        if (esp_avrc_tg_set_rn_evt_cap(&ev) != ESP_OK) ESP_LOGW(TAG, "avisos de faixa nova recusados (falta o patch bt-avrc-titulo?)");
        esp_a2d_register_callback(a2d_cb);
        esp_a2d_source_register_data_callback(dar_som);
        ESP_ERROR_CHECK(esp_a2d_source_init());
        esp_bt_gap_set_scan_mode(ESP_BT_CONNECTABLE, ESP_BT_GENERAL_DISCOVERABLE);
        ESP_LOGI(TAG, "visível como \"%s\"", NOME_BT);
    }
    xTaskCreate(tarefa, "bt_ctl", 4096, NULL, 4, NULL);
}

// ---- procura pedida na página de configuração ----
// No modo de configuração o rádio (A2DP) não arranca: liga-se só o Bluetooth básico para ver o que há à volta.
static volatile bool s_proc_ativa;
static bool s_bt_basico;

static void proc_gravar(void)
{
    char v[300];
    size_t k = 0;
    v[0] = 0;
    for (int i = 0; i < s_nap; i++)
        if (s_ap[i].nome[0] && k + strlen(s_ap[i].nome) + 2 < sizeof v)
            k += snprintf(v + k, sizeof v - k, "%s%s", k ? "\n" : "", s_ap[i].nome);
    if (k) nvs_txt_gravar("bt_vistos", v);
}

static void proc_tarefa(void *x)
{
    s_nap = 0;
    s_busca = true;
    ESP_LOGI(TAG, "página: a procurar aparelhos Bluetooth...");
    if (esp_bt_gap_start_discovery(ESP_BT_INQ_MODE_GENERAL_INQUIRY, 8, 0) != ESP_OK) s_busca = false;
    for (int i = 0; i < 150 && s_busca; i++) vTaskDelay(pdMS_TO_TICKS(100));
    if (s_busca) { esp_bt_gap_cancel_discovery(); vTaskDelay(pdMS_TO_TICKS(500)); s_busca = false; }
    // muitos aparelhos não dizem o nome na procura: pergunta-se a cada um (até 6)
    for (int i = 0, k = 0; i < s_nap && k < 6; i++) {
        if (s_ap[i].nome[0]) continue;
        k++;
        esp_bt_gap_read_remote_name(s_ap[i].bda);
        for (int j = 0; j < 30 && !s_ap[i].nome[0]; j++) vTaskDelay(pdMS_TO_TICKS(100));
    }
    proc_gravar();
    ESP_LOGI(TAG, "página: procura terminada, %d aparelhos", s_nap);
    s_proc_ativa = false;
    vTaskDelete(NULL);
}

bool bt_procura_iniciar(void)
{
    if (s_proc_ativa) return true;
    if (!s_bt_basico) {
        esp_bt_controller_mem_release(ESP_BT_MODE_BLE);
        esp_bt_controller_config_t c = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
        esp_bluedroid_config_t b = BT_BLUEDROID_INIT_CONFIG_DEFAULT();
        if (esp_bt_controller_init(&c) != ESP_OK || esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT) != ESP_OK ||
            esp_bluedroid_init_with_cfg(&b) != ESP_OK || esp_bluedroid_enable() != ESP_OK) {
            ESP_LOGE(TAG, "página: o Bluetooth não arrancou");
            return false;
        }
        esp_bt_gap_register_callback(gap_cb);
        esp_bt_gap_set_device_name(NOME_BT);
        s_bt_basico = true;
    }
    s_proc_ativa = true;
    if (xTaskCreate(proc_tarefa, "bt_proc", 3072, NULL, 4, NULL) != pdPASS) { s_proc_ativa = false; return false; }
    return true;
}

void bt_procura_json(char *o, size_t max)
{
    size_t k = snprintf(o, max, "{\"a\":%s,\"v\":[", s_proc_ativa ? "true" : "false");
    bool usado[16] = {0};
    // os mais perto primeiro; aparelhos sem nome ficam de fora
    for (int n = 0; n < s_nap; n++) {
        int m = -1;
        for (int i = 0; i < s_nap; i++)
            if (!usado[i] && s_ap[i].nome[0] && (m < 0 || s_ap[i].rssi > s_ap[m].rssi)) m = i;
        if (m < 0) break;
        usado[m] = true;
        char t[90];
        if (!json_txt(s_ap[m].nome, t, sizeof t) || k + strlen(t) + 6 > max) continue;
        k += snprintf(o + k, max - k, "%s\"%s\"", o[k - 1] == '[' ? "" : ",", t);
    }
    snprintf(o + k, max - k, "]}");
}
