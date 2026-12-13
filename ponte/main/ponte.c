// GuardBox - ponte Bluetooth para o tacógrafo VDO DTCO
// Corre numa ESP32-WROOM-32D (ESP32 original, com Bluetooth clássico).
//
// O que faz:
//   1. procura o tacógrafo pelo Bluetooth clássico (nome com "DTCO" ou "VDO")
//      ou liga-se ao endereço que a placa grande mandar;
//   2. emparelha (o PIN que o tacógrafo mostrar é escrito na tela do GuardBox);
//   3. abre um canal série (SPP) com o tacógrafo e passa à placa grande,
//      pela UART2, tudo o que receber; o que a placa mandar segue para o tacógrafo.
//
// Ligação à placa grande (JC4880P443, barra de pinos 2x13):
//   ESP32 GPIO17 (TX2) -> GPIO29 da placa (RX)
//   ESP32 GPIO16 (RX2) <- GPIO28 da placa (TX)
//   5V e GND
//
// Protocolo com a placa (linhas de texto, 115200 baud, terminam em \n):
//   ponte -> placa
//     $GB,VER,<versão>
//     $GB,EST,<estado>[,<detalhe>]   estados: INICIO PROCURA LIGANDO PIN LIGADO SEMALVO ERRO
//     $GB,VIS,<mac>,<nome>           aparelho Bluetooth visto na procura
//     $GB,PIN?,<mac>                 o tacógrafo pede o PIN
//     $GB,NUM,<número>               confirmar este número (só informativo, aceita sozinho)
//     $GB,DAD,<hex>                  dados recebidos do tacógrafo
//   placa -> ponte
//     $GB,PIN,<dígitos>              PIN mostrado no tacógrafo
//     $GB,MAC,<aa:bb:cc:dd:ee:ff>    ligar a este aparelho
//     $GB,ESQ                        esquecer o tacógrafo emparelhado
//     $GB,ENV,<hex>                  mandar estes bytes ao tacógrafo
//     $GB,PROC                       procurar de novo agora
//
// Desde a 0.2.0 a ponte também dá internet à placa grande pelo Wi-Fi
// (ver rede.c) e os fios andam a 921600 baud.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdarg.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "driver/uart.h"
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_bt_device.h"
#include "esp_gap_bt_api.h"
#include "esp_spp_api.h"
#include "comum.h"

#define TAG           "ponte"

#define PLACA_UART    UART_NUM_2
#define PLACA_TX      17
#define PLACA_RX      16
#define PLACA_BAUD    921600   // rápido: a internet da placa grande também passa aqui

typedef enum { E_INICIO, E_PROCURA, E_LIGANDO, E_PIN, E_LIGADO, E_SEMALVO, E_ERRO } estado_t;
static const char *EST_TXT[] = {"INICIO", "PROCURA", "LIGANDO", "PIN", "LIGADO", "SEMALVO", "ERRO"};

static volatile estado_t s_estado = E_INICIO;
static char s_detalhe[48] = "";
static volatile bool s_ocupado = false;        // procura ou ligação em curso
static volatile int64_t s_proxima_tentativa = 0;
static volatile uint32_t s_spp_handle = 0;
static esp_bd_addr_t s_alvo;
static volatile bool s_tem_alvo = false;
static esp_bd_addr_t s_pin_bda;
static volatile bool s_pin_pendente = false;   // legacy PIN (PIN_REQ)
static volatile bool s_chave_pendente = false; // SSP passkey (KEY_REQ)
static volatile int s_falhas = 0;

static SemaphoreHandle_t s_tx_mutex;

// ------------------------------------------------------------------ util

void placa_escrever(const char *txt, size_t n)
{
    xSemaphoreTake(s_tx_mutex, portMAX_DELAY);
    uart_write_bytes(PLACA_UART, txt, n);
    uart_write_bytes(PLACA_UART, "\n", 1);
    xSemaphoreGive(s_tx_mutex);
}

void placa_linha(const char *fmt, ...)
{
    char b[300];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b - 2, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof b - 2) n = sizeof b - 2;
    b[n++] = '\n';
    xSemaphoreTake(s_tx_mutex, portMAX_DELAY);
    uart_write_bytes(PLACA_UART, b, n);
    xSemaphoreGive(s_tx_mutex);
}

static void mac_txt(const uint8_t *m, char *out)
{
    sprintf(out, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
}

static bool txt_mac(const char *s, uint8_t *m)
{
    unsigned v[6];
    if (sscanf(s, "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) return false;
    for (int i = 0; i < 6; i++) m[i] = (uint8_t)v[i];
    return true;
}

static bool contem_sem_caixa(const char *txt, const char *pal)
{
    size_t n = strlen(pal);
    for (; *txt; txt++) {
        size_t i = 0;
        while (i < n && txt[i] && toupper((unsigned char)txt[i]) == toupper((unsigned char)pal[i])) i++;
        if (i == n) return true;
    }
    return false;
}

static bool parece_tacografo(const char *nome)
{
    return contem_sem_caixa(nome, "DTCO") || contem_sem_caixa(nome, "VDO") ||
           contem_sem_caixa(nome, "TACHO") || contem_sem_caixa(nome, "20876740");
}

static void mudar_estado(estado_t e, const char *det)
{
    s_estado = e;
    snprintf(s_detalhe, sizeof s_detalhe, "%s", det ? det : "");
    if (s_detalhe[0]) placa_linha("$GB,EST,%s,%s", EST_TXT[e], s_detalhe);
    else placa_linha("$GB,EST,%s", EST_TXT[e]);
    ESP_LOGI(TAG, "estado %s %s", EST_TXT[e], s_detalhe);
}

static void tentar_daqui(int segundos)
{
    s_proxima_tentativa = esp_timer_get_time() + (int64_t)segundos * 1000000;
}

// ------------------------------------------------------------------ alvo guardado (NVS)

static void alvo_guardar(const uint8_t *m)
{
    memcpy(s_alvo, m, 6);
    s_tem_alvo = true;
    nvs_handle_t h;
    if (nvs_open("ponte", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_blob(h, "alvo", m, 6);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void alvo_esquecer(void)
{
    s_tem_alvo = false;
    nvs_handle_t h;
    if (nvs_open("ponte", NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_key(h, "alvo");
        nvs_commit(h);
        nvs_close(h);
    }
}

static void alvo_carregar(void)
{
    nvs_handle_t h;
    size_t n = 6;
    if (nvs_open("ponte", NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_blob(h, "alvo", s_alvo, &n) == ESP_OK && n == 6) s_tem_alvo = true;
        nvs_close(h);
    }
    if (!s_tem_alvo) {
        // já emparelhado antes? usa o primeiro aparelho emparelhado
        int num = esp_bt_gap_get_bond_device_num();
        if (num > 0) {
            esp_bd_addr_t lista[4];
            int k = num > 4 ? 4 : num;
            if (esp_bt_gap_get_bond_device_list(&k, lista) == ESP_OK && k > 0) {
                memcpy(s_alvo, lista[0], 6);
                s_tem_alvo = true;
            }
        }
    }
}

// ------------------------------------------------------------------ GAP (procura e emparelhamento)

#define MAX_VISTOS 12
static esp_bd_addr_t s_vistos[MAX_VISTOS];
static int s_n_vistos = 0;

static bool ja_visto(const uint8_t *m)
{
    for (int i = 0; i < s_n_vistos; i++) if (!memcmp(s_vistos[i], m, 6)) return true;
    if (s_n_vistos < MAX_VISTOS) memcpy(s_vistos[s_n_vistos++], m, 6);
    return false;
}

static void nome_do_resultado(esp_bt_gap_cb_param_t *p, char *nome, size_t max)
{
    nome[0] = 0;
    for (int i = 0; i < p->disc_res.num_prop; i++) {
        esp_bt_gap_dev_prop_t *pr = &p->disc_res.prop[i];
        if (pr->type == ESP_BT_GAP_DEV_PROP_BDNAME && pr->len > 0) {
            size_t n = pr->len < (int)max - 1 ? pr->len : max - 1;
            memcpy(nome, pr->val, n);
            nome[n] = 0;
            return;
        }
        if (pr->type == ESP_BT_GAP_DEV_PROP_EIR && pr->val) {
            uint8_t len = 0;
            uint8_t *d = esp_bt_gap_resolve_eir_data(pr->val, ESP_BT_EIR_TYPE_CMPL_LOCAL_NAME, &len);
            if (!d) d = esp_bt_gap_resolve_eir_data(pr->val, ESP_BT_EIR_TYPE_SHORT_LOCAL_NAME, &len);
            if (d && len) {
                size_t n = len < max - 1 ? len : max - 1;
                memcpy(nome, d, n);
                nome[n] = 0;
                return;
            }
        }
    }
}

static void gap_cb(esp_bt_gap_cb_event_t ev, esp_bt_gap_cb_param_t *p)
{
    char m[18];
    switch (ev) {
    case ESP_BT_GAP_DISC_RES_EVT: {
        char nome[64];
        nome_do_resultado(p, nome, sizeof nome);
        if (ja_visto(p->disc_res.bda)) break;
        mac_txt(p->disc_res.bda, m);
        placa_linha("$GB,VIS,%s,%s", m, nome[0] ? nome : "?");
        if (!s_tem_alvo && nome[0] && parece_tacografo(nome)) {
            ESP_LOGI(TAG, "tacógrafo encontrado: %s %s", m, nome);
            alvo_guardar(p->disc_res.bda);
            esp_bt_gap_cancel_discovery();
        }
        break;
    }
    case ESP_BT_GAP_DISC_STATE_CHANGED_EVT:
        if (p->disc_st_chg.state == ESP_BT_GAP_DISCOVERY_STOPPED) {
            s_ocupado = false;
            if (s_tem_alvo) {
                tentar_daqui(0);                 // liga já
            } else {
                mudar_estado(E_SEMALVO, "nenhum DTCO visível");
                tentar_daqui(20);
            }
        }
        break;
    case ESP_BT_GAP_AUTH_CMPL_EVT:
        s_pin_pendente = s_chave_pendente = false;
        if (p->auth_cmpl.stat == ESP_BT_STATUS_SUCCESS) {
            ESP_LOGI(TAG, "emparelhado com %s", (char *)p->auth_cmpl.device_name);
        } else {
            char d[24];
            snprintf(d, sizeof d, "emparelhar falhou %d", p->auth_cmpl.stat);
            mudar_estado(E_ERRO, d);
        }
        break;
    case ESP_BT_GAP_PIN_REQ_EVT:
        memcpy(s_pin_bda, p->pin_req.bda, 6);
        s_pin_pendente = true;
        mac_txt(p->pin_req.bda, m);
        mudar_estado(E_PIN, "escrever o PIN do tacógrafo");
        placa_linha("$GB,PIN?,%s", m);
        break;
    case ESP_BT_GAP_KEY_REQ_EVT:
        memcpy(s_pin_bda, p->key_req.bda, 6);
        s_chave_pendente = true;
        mac_txt(p->key_req.bda, m);
        mudar_estado(E_PIN, "escrever o PIN do tacógrafo");
        placa_linha("$GB,PIN?,%s", m);
        break;
    case ESP_BT_GAP_CFM_REQ_EVT:
        placa_linha("$GB,NUM,%06lu", (unsigned long)p->cfm_req.num_val);
        esp_bt_gap_ssp_confirm_reply(p->cfm_req.bda, true);
        break;
    case ESP_BT_GAP_KEY_NOTIF_EVT:
        placa_linha("$GB,NUM,%06lu", (unsigned long)p->key_notif.passkey);
        break;
    default:
        break;
    }
}

static void responder_pin(const char *digitos)
{
    size_t n = strlen(digitos);
    if (n == 0 || n > 16) return;
    if (s_chave_pendente) {
        uint32_t chave = (uint32_t)strtoul(digitos, NULL, 10);
        esp_bt_gap_ssp_passkey_reply(s_pin_bda, true, chave);
        s_chave_pendente = false;
    } else if (s_pin_pendente) {
        esp_bt_pin_code_t pin;
        memcpy(pin, digitos, n);
        esp_bt_gap_pin_reply(s_pin_bda, true, (uint8_t)n, pin);
        s_pin_pendente = false;
    } else {
        // guardado para quando pedir (emparelhamento antigo com PIN fixo)
        esp_bt_pin_code_t pin;
        memcpy(pin, digitos, n);
        esp_bt_gap_set_pin(ESP_BT_PIN_TYPE_FIXED, (uint8_t)n, pin);
        return;
    }
    mudar_estado(E_LIGANDO, "PIN enviado");
}

// ------------------------------------------------------------------ SPP (canal série)

static void spp_cb(esp_spp_cb_event_t ev, esp_spp_cb_param_t *p)
{
    char m[18];
    switch (ev) {
    case ESP_SPP_INIT_EVT:
        esp_bt_gap_set_device_name("GuardBox-ponte");
        esp_bt_gap_set_scan_mode(ESP_BT_CONNECTABLE, ESP_BT_NON_DISCOVERABLE);
        ESP_LOGI(TAG, "SPP pronto");
        break;
    case ESP_SPP_DISCOVERY_COMP_EVT:
        if (p->disc_comp.status == ESP_SPP_SUCCESS && p->disc_comp.scn_num > 0) {
            int escolha = 0;
            for (int i = 0; i < p->disc_comp.scn_num; i++) {
                const char *sn = p->disc_comp.service_name[i];
                ESP_LOGI(TAG, "serviço %d: canal %d %s", i, p->disc_comp.scn[i], sn ? sn : "");
                if (sn && (contem_sem_caixa(sn, "ITS") || contem_sem_caixa(sn, "DTCO"))) escolha = i;
            }
            char d[40];
            snprintf(d, sizeof d, "canal %d %s", p->disc_comp.scn[escolha],
                     p->disc_comp.service_name[escolha] ? p->disc_comp.service_name[escolha] : "");
            mudar_estado(E_LIGANDO, d);
            esp_spp_connect(ESP_SPP_SEC_AUTHENTICATE, ESP_SPP_ROLE_MASTER, p->disc_comp.scn[escolha], s_alvo);
        } else {
            s_ocupado = false;
            s_falhas++;
            mudar_estado(E_ERRO, "tacógrafo não responde");
            tentar_daqui(s_falhas < 5 ? 10 : 60);
        }
        break;
    case ESP_SPP_OPEN_EVT:
        if (p->open.status == ESP_SPP_SUCCESS) {
            s_spp_handle = p->open.handle;
            s_falhas = 0;
            mac_txt(p->open.rem_bda, m);
            mudar_estado(E_LIGADO, m);
        } else {
            s_ocupado = false;
            s_falhas++;
            mudar_estado(E_ERRO, "ligação recusada");
            tentar_daqui(s_falhas < 5 ? 10 : 60);
        }
        break;
    case ESP_SPP_CLOSE_EVT:
        s_spp_handle = 0;
        s_ocupado = false;
        mudar_estado(E_ERRO, "ligação fechada");
        tentar_daqui(5);
        break;
    case ESP_SPP_DATA_IND_EVT: {
        // dados do tacógrafo -> placa, em hex, 64 bytes por linha
        static const char H[] = "0123456789abcdef";
        const uint8_t *d = p->data_ind.data;
        int resto = p->data_ind.len;
        while (resto > 0) {
            int n = resto > 64 ? 64 : resto;
            char hex[130];
            for (int i = 0; i < n; i++) { hex[2 * i] = H[d[i] >> 4]; hex[2 * i + 1] = H[d[i] & 15]; }
            hex[2 * n] = 0;
            placa_linha("$GB,DAD,%s", hex);
            d += n;
            resto -= n;
        }
        break;
    }
    default:
        break;
    }
}

// ------------------------------------------------------------------ comandos da placa

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    c = (char)tolower((unsigned char)c);
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static void comando(char *l)
{
    if (strncmp(l, "$GB,", 4) != 0) return;
    if (rede_comando(l)) return;
    char *c = l + 4;
    if (!strncmp(c, "PIN,", 4)) {
        responder_pin(c + 4);
    } else if (!strncmp(c, "MAC,", 4)) {
        uint8_t m[6];
        if (txt_mac(c + 4, m)) {
            alvo_guardar(m);
            if (s_spp_handle) esp_spp_disconnect(s_spp_handle);
            esp_bt_gap_cancel_discovery();
            s_ocupado = false;
            tentar_daqui(1);
        }
    } else if (!strcmp(c, "ESQ")) {
        if (s_spp_handle) esp_spp_disconnect(s_spp_handle);
        if (s_tem_alvo) esp_bt_gap_remove_bond_device(s_alvo);
        alvo_esquecer();
        s_ocupado = false;
        mudar_estado(E_SEMALVO, "tacógrafo esquecido");
        tentar_daqui(2);
    } else if (!strcmp(c, "PROC")) {
        if (!s_spp_handle && !s_ocupado) tentar_daqui(0);
    } else if (!strncmp(c, "ENV,", 4)) {
        if (!s_spp_handle) return;
        static uint8_t b[256];
        int n = 0;
        for (const char *h = c + 4; h[0] && h[1] && n < (int)sizeof b; h += 2) {
            int a = hex_val(h[0]), z = hex_val(h[1]);
            if (a < 0 || z < 0) break;
            b[n++] = (uint8_t)(a << 4 | z);
        }
        if (n) esp_spp_write(s_spp_handle, n, b);
    }
}

static void tarefa_uart(void *arg)
{
    (void)arg;
    static char linha[1200];
    int pos = 0;
    uint8_t buf[128];
    while (true) {
        int n = uart_read_bytes(PLACA_UART, buf, sizeof buf, pdMS_TO_TICKS(50));
        for (int i = 0; i < n; i++) {
            char ch = (char)buf[i];
            if (ch == '\r') continue;
            if (ch == '\n') {
                linha[pos] = 0;
                if (pos) comando(linha);
                pos = 0;
            } else if (pos < (int)sizeof linha - 1) {
                linha[pos++] = ch;
            } else {
                pos = 0;   // linha demasiado longa: descarta
            }
        }
    }
}

// ------------------------------------------------------------------ controlo

static void tarefa_controlo(void *arg)
{
    (void)arg;
    int64_t ult_est = 0, ult_ver = 0;
    while (true) {
        int64_t agora = esp_timer_get_time();
        if (!s_spp_handle && !s_ocupado && !s_pin_pendente && !s_chave_pendente &&
            agora >= s_proxima_tentativa) {
            s_ocupado = true;
            if (s_tem_alvo) {
                char m[18];
                mac_txt(s_alvo, m);
                mudar_estado(E_LIGANDO, m);
                if (esp_spp_start_discovery(s_alvo) != ESP_OK) {
                    s_ocupado = false;
                    tentar_daqui(10);
                }
            } else {
                s_n_vistos = 0;
                mudar_estado(E_PROCURA, "");
                if (esp_bt_gap_start_discovery(ESP_BT_INQ_MODE_GENERAL_INQUIRY, 10, 0) != ESP_OK) {
                    s_ocupado = false;
                    tentar_daqui(10);
                }
            }
        }
        // a placa pode ter arrancado depois: repete o estado de 2 em 2 s
        if (agora - ult_est > 2000000) {
            ult_est = agora;
            if (s_detalhe[0]) placa_linha("$GB,EST,%s,%s", EST_TXT[s_estado], s_detalhe);
            else placa_linha("$GB,EST,%s", EST_TXT[s_estado]);
            rede_estado_periodico();
        }
        if (agora - ult_ver > 10000000) {
            ult_ver = agora;
            placa_linha("$GB,VER,%s", PONTE_VERSAO);
        }
        vTaskDelay(pdMS_TO_TICKS(250));
    }
}

void app_main(void)
{
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    s_tx_mutex = xSemaphoreCreateMutex();
    const uart_config_t cfg = {
        .baud_rate = PLACA_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    uart_driver_install(PLACA_UART, 4096, 16384, 0, NULL, 0);
    uart_param_config(PLACA_UART, &cfg);
    uart_set_pin(PLACA_UART, PLACA_TX, PLACA_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);

    ESP_LOGI(TAG, "GuardBox ponte v%s - Luiz Alberto Cardoso", PONTE_VERSAO);
    placa_linha("$GB,VER,%s", PONTE_VERSAO);
    mudar_estado(E_INICIO, "");

    // Bluetooth clássico apenas
    ESP_ERROR_CHECK(esp_bt_controller_mem_release(ESP_BT_MODE_BLE));
    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_bt_controller_init(&bt_cfg));
    ESP_ERROR_CHECK(esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT));
    esp_bluedroid_config_t bd_cfg = BT_BLUEDROID_INIT_CONFIG_DEFAULT();
    bd_cfg.ssp_en = true;
    ESP_ERROR_CHECK(esp_bluedroid_init_with_cfg(&bd_cfg));
    ESP_ERROR_CHECK(esp_bluedroid_enable());

    ESP_ERROR_CHECK(esp_bt_gap_register_callback(gap_cb));
    ESP_ERROR_CHECK(esp_spp_register_callback(spp_cb));
    esp_spp_cfg_t spp_cfg = {
        .mode = ESP_SPP_MODE_CB,
        .enable_l2cap_ertm = true,
        .tx_buffer_size = 0,
    };
    ESP_ERROR_CHECK(esp_spp_enhanced_init(&spp_cfg));

    // o tacógrafo mostra o PIN e o GuardBox escreve-o: só teclado
    esp_bt_sp_param_t tipo = ESP_BT_SP_IOCAP_MODE;
    esp_bt_io_cap_t iocap = ESP_BT_IO_CAP_IN;
    esp_bt_gap_set_security_param(tipo, &iocap, sizeof(uint8_t));
    esp_bt_pin_code_t vazio = {0};
    esp_bt_gap_set_pin(ESP_BT_PIN_TYPE_VARIABLE, 0, vazio);

    // Wi-Fi e internet para a placa grande (o rádio é partilhado com o Bluetooth)
    rede_iniciar();

    alvo_carregar();
    if (s_tem_alvo) {
        char m[18];
        mac_txt(s_alvo, m);
        ESP_LOGI(TAG, "tacógrafo guardado: %s", m);
    }
    tentar_daqui(1);

    xTaskCreate(tarefa_uart, "uart", 4096, NULL, 10, NULL);
    xTaskCreate(tarefa_controlo, "controlo", 4096, NULL, 9, NULL);
}
