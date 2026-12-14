// GuardBox - ponte Bluetooth para o tacógrafo VDO DTCO 4.1
// Corre numa ESP32-WROOM-32D.
//
// 0.3.0: o DTCO 4.1 só tem Bluetooth de baixo consumo (BLE), por isso a
// ponte deixou o Bluetooth clássico e fala BLE (NimBLE), como a app
// TacoGuard do telemóvel (que já recebe os dados ao vivo):
//   1. procura o tacógrafo (nome "DTCO-<número>") ou liga ao que já conhece;
//   2. emparelha: o tacógrafo e o GuardBox mostram o mesmo código de 6
//      números; confirma-se com OK no tacógrafo (só da primeira vez);
//   3. serviço de Diagnóstico da especificação "Smart tachograph version 2 –
//      Transport protocol for ITS": dá créditos ao tacógrafo e pede os dados
//      do motorista 1 (ISO 14229 ReadDataByIdentifier 22 + DID ISO 16844-7);
//   4. manda cada valor à placa grande numa linha $GB,TD.
//
// Ligação à placa grande (JC4880P443, barra de pinos 2x13):
//   ESP32 GPIO17 (TX2) -> GPIO29 da placa (RX)
//   ESP32 GPIO16 (RX2) <- GPIO28 da placa (TX)
//   5V e GND
//
// Protocolo com a placa (linhas de texto, 921600 baud, terminam em \n):
//   ponte -> placa
//     $GB,VER,<versão>
//     $GB,EST,<estado>[,<detalhe>]   estados: INICIO PROCURA LIGANDO PIN LIGADO SEMALVO ERRO
//     $GB,VIS,<mac>,<nome>           aparelho Bluetooth visto na procura
//     $GB,PIN?,<mac>                 o tacógrafo pede para escrever um código
//     $GB,NUM,<número>               código a comparar com o do tacógrafo
//     $GB,DAD,<hex>                  bytes recebidos do tacógrafo (registo)
//     $GB,TD,<did>,<hex>             valor de um dado do tacógrafo (DID em hex)
//     $GB,TDX,<did>,<código>         o tacógrafo recusou esse dado
//   placa -> ponte
//     $GB,PIN,<dígitos>              código escrito na tela
//     $GB,MAC,<aa:bb:cc:dd:ee:ff>    ligar a este aparelho
//     $GB,ESQ                        esquecer o tacógrafo emparelhado
//     $GB,ENV,<hex>                  mandar estes bytes ao tacógrafo (canal de dados)
//     $GB,PROC                       procurar de novo agora
//
// A ponte também dá internet à placa grande pelo Wi-Fi (ver rede.c).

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
#include "esp_random.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "driver/uart.h"
#include "esp_bt.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "comum.h"
#include "esp_http_client.h"

// 0.4.0: o DTCO 4.1 não aceita emparelhar com a ponte (erros 13 e 7 nos
// testes de 14 dez 2026). Os dados do tacógrafo vêm agora da app TacoGuard
// do telefone (que está ligada ao tacógrafo), pelo Wi-Fi do hotspot. O código
// BLE fica guardado mas desligado, para a ponte não ocupar o tacógrafo.
#define USAR_BLE_TACHO 0
#define TEL_PORTA      47800
#if !USAR_BLE_TACHO
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#endif

void ble_store_config_init(void);

#define TAG           "ponte"

#define PLACA_UART    UART_NUM_2
#define PLACA_TX      17
#define PLACA_RX      16
#define PLACA_BAUD    921600   // rápido: a internet da placa grande também passa aqui

typedef enum { E_INICIO, E_PROCURA, E_LIGANDO, E_PIN, E_LIGADO, E_SEMALVO, E_ERRO } estado_t;
static const char *EST_TXT[] = {"INICIO", "PROCURA", "LIGANDO", "PIN", "LIGADO", "SEMALVO", "ERRO"};

// canais da especificação (serviço de Diagnóstico)
#define UUID_FIFO     "e413960c-75ba-4ca9-8a67-99bc052a1b13"
#define UUID_CREDITOS "e168d1a6-304f-42b4-ab96-4cd1d4efebd9"

static volatile estado_t s_estado = E_INICIO;
static char s_detalhe[96] = "";
static volatile bool s_sincronizado = false;   // NimBLE pronto
static uint8_t s_own_addr_type;
static volatile int64_t s_proxima_tentativa = 0;
static volatile bool s_ocupado = false;         // procura ou ligação em curso
static volatile uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static volatile bool s_pronto = false;          // canais subscritos: pode pedir dados
static volatile bool s_cifrado = false;
static volatile int s_falhas = 0;
static volatile int64_t s_ligado_desde = 0;
static volatile bool s_a_preparar_falhou = false;   // à espera que a ligação caia
static volatile bool s_religar_ja = false;          // 0.3.4: religar logo depois de cair

static ble_addr_t s_alvo;
static volatile bool s_tem_alvo = false;
static volatile bool s_achado = false;
// 0.3.3: candidato da procura (o tacógrafo de sinal mais forte)
#define RSSI_CABINE (-75)    // dBm: mais fraco que isto é de outro camião
static ble_addr_t s_cand_addr;
static int s_cand_rssi = -127;
static char s_cand_nome[40] = "";
static ble_addr_t s_achado_addr;

static volatile bool s_pin_pendente = false;
static volatile uint16_t s_pin_conn = BLE_HS_CONN_HANDLE_NONE;

// pegas (handles) dos canais
static uint16_t s_h_fifo, s_h_fifo_cccd, s_h_cred, s_h_cred_cccd;
static uint8_t s_p_fifo, s_p_cred;              // propriedades

static SemaphoreHandle_t s_tx_mutex;
static SemaphoreHandle_t s_op;                  // fim de uma operação GATT
static volatile int s_op_rc;
static SemaphoreHandle_t s_resp;                // resposta a um pedido de dados
static volatile int s_creditos = -1;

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

// endereço BLE: guardado ao contrário (byte 0 = o último do texto)
static void mac_txt(const ble_addr_t *a, char *out)
{
    const uint8_t *m = a->val;
    sprintf(out, "%02x:%02x:%02x:%02x:%02x:%02x", m[5], m[4], m[3], m[2], m[1], m[0]);
}

static bool txt_mac(const char *s, ble_addr_t *a)
{
    unsigned v[6];
    if (sscanf(s, "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) return false;
    for (int i = 0; i < 6; i++) a->val[5 - i] = (uint8_t)v[i];
    a->type = BLE_ADDR_PUBLIC;
    return true;
}

static void hex_txt(const uint8_t *d, int n, char *out)
{
    static const char H[] = "0123456789abcdef";
    for (int i = 0; i < n; i++) { out[2 * i] = H[d[i] >> 4]; out[2 * i + 1] = H[d[i] & 15]; }
    out[2 * n] = 0;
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

// último passo da ligação (aparece no ecrã se a ligação cair)
static char s_fase[40] = "";
static void fase(const char *f)
{
    snprintf(s_fase, sizeof s_fase, "%s", f);
    ESP_LOGI(TAG, "passo: %s", f);
}

static void tentar_daqui(int segundos)
{
    s_proxima_tentativa = esp_timer_get_time() + (int64_t)segundos * 1000000;
}

// ------------------------------------------------------------------ alvo guardado (NVS)

static void alvo_guardar(const ble_addr_t *a)
{
    s_alvo = *a;
    s_tem_alvo = true;
    nvs_handle_t h;
    if (nvs_open("ponte", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_blob(h, "alvo_le", a, sizeof *a);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void alvo_esquecer(void)
{
    s_tem_alvo = false;
    nvs_handle_t h;
    if (nvs_open("ponte", NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_key(h, "alvo_le");
        nvs_erase_key(h, "alvo");     // o da 0.2.0 (Bluetooth clássico)
        nvs_commit(h);
        nvs_close(h);
    }
}

static void alvo_carregar(void)
{
    nvs_handle_t h;
    size_t n = sizeof s_alvo;
    if (nvs_open("ponte", NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_blob(h, "alvo_le", &s_alvo, &n) == ESP_OK && n == sizeof s_alvo) s_tem_alvo = true;
        nvs_close(h);
    }
}

// ------------------------------------------------------------------ dados do tacógrafo (ITS v2)

// Dados do motorista 1 (DID da ISO 16844-7), pela ordem da app TacoGuard.
// Registo real do DTCO-20876740 (app TacoGuard, 14 dez 2026): canais com
// "escrever sem resposta" + indicação; pedido 01 01 22 F9 03 -> 01 01 62 F9 03 00.
static const uint16_t DIDS[] = {
    0xF903, 0xF902, 0xF923, 0xF925, 0xF927, 0xF99A, 0xF99B, 0xF9B3, 0xF9B1, 0xF9AD, 0xF9AF,
    0xF9C2, 0xF9C0, 0xF9B9, 0xF99C, 0xF9A1, 0xF997, 0xF998, 0xF9AB, 0xF9A0, 0xF90B, 0xF906,
};
#define N_DIDS (sizeof DIDS / sizeof DIDS[0])
// principais: nunca ficam de fora mesmo que o tacógrafo os recuse uma vez
static bool principal(uint16_t d)
{
    return d == 0xF903 || d == 0xF902 || d == 0xF923 || d == 0xF925 || d == 0xF927 ||
           d == 0xF99A || d == 0xF99B || d == 0xF99C;
}
static bool s_recusado[N_DIDS];
static volatile uint16_t s_ult_did = 0;

static bool s_hdr = true;            // pacotes com os 2 bytes de cabeçalho da especificação
static uint8_t s_msg[512];
static int s_msg_n = 0, s_msg_total = 0, s_msg_got = 0;

static int escrever(uint16_t h, uint8_t props, const uint8_t *d, int n);

static void uds(const uint8_t *m, int n)
{
    if (n <= 0) return;
    if (m[0] == 0x62 && n >= 3) {
        uint16_t did = (uint16_t)(m[1] << 8 | m[2]);
        char hx[2 * 64 + 1];
        int k = n - 3 > 64 ? 64 : n - 3;
        hex_txt(m + 3, k, hx);
        placa_linha("$GB,TD,%04x,%s", did, hx);
        xSemaphoreGive(s_resp);
    } else if (m[0] == 0x7F && n >= 3) {
        if (m[2] == 0x78) return;                 // "espere": a resposta vem depois
        uint16_t did = s_ult_did;
        placa_linha("$GB,TDX,%04x,%02x", did, m[2]);
        if (m[2] == 0x31 && !principal(did)) {
            for (size_t i = 0; i < N_DIDS; i++) if (DIDS[i] == did) s_recusado[i] = true;
        }
        xSemaphoreGive(s_resp);
    } else {
        xSemaphoreGive(s_resp);
    }
}

// um pacote do canal de dados (FIFO)
static void rx_fifo(const uint8_t *d, int n)
{
    // devolve um crédito por cada pacote recebido
    static const uint8_t um = 0x01;
    if (s_h_cred) escrever(s_h_cred, s_p_cred, &um, 1);

    if (!s_hdr || n < 2) { uds(d, n); return; }
    uint8_t a = d[0], b = d[1];
    if (b == 0x01 && a >= 1) {                    // 1.º pacote: a = total de pacotes
        s_msg_n = 0;
        s_msg_total = a;
        s_msg_got = 1;
    } else if (a == 0x00) {                       // seguintes: 00 + número
        s_msg_got++;
    } else {                                      // sem cabeçalho
        int k = n > (int)sizeof s_msg ? (int)sizeof s_msg : n;
        memcpy(s_msg, d, k);
        uds(s_msg, k);
        s_msg_n = 0;
        return;
    }
    int k = n - 2;
    if (s_msg_n + k > (int)sizeof s_msg) k = (int)sizeof s_msg - s_msg_n;
    if (k > 0) { memcpy(s_msg + s_msg_n, d + 2, k); s_msg_n += k; }
    if (s_msg_got < s_msg_total) return;
    uds(s_msg, s_msg_n);
    s_msg_n = 0;
}

static void rx(uint16_t h, const uint8_t *d, int n)
{
    // registo em bruto para a placa (fica no cartão SD)
    for (int o = 0; o < n; o += 64) {
        char hx[129];
        int k = n - o > 64 ? 64 : n - o;
        hex_txt(d + o, k, hx);
        placa_linha("$GB,DAD,%s", hx);
    }
    if (h == s_h_cred) {
        int v = n ? d[0] : -1;
        if (v == 0xFF) {
            mudar_estado(E_ERRO, "o tacógrafo recusou (créditos FF)");
            return;
        }
        s_creditos = v;
    } else if (h == s_h_fifo) {
        rx_fifo(d, n);
    }
}

// ------------------------------------------------------------------ GATT (operações à espera do fim)

// 0.3.1: limpa um sinal antigo antes de começar uma operação. Na 0.3.0 o
// sinal deixado por uma ligação que caiu fazia a operação seguinte "falhar"
// logo, e a ponte desligava-se a si própria sem parar ("ligação fechada (534)").
static void op_limpar(void)
{
    xSemaphoreTake(s_op, 0);
}

static int op_esperar(int ms)
{
    if (xSemaphoreTake(s_op, pdMS_TO_TICKS(ms)) != pdTRUE) return BLE_HS_ETIMEOUT;
    return s_op_rc;
}

static void op_fim(int rc)
{
    s_op_rc = rc;
    xSemaphoreGive(s_op);
}

static int cb_escrita(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg)
{
    (void)conn; (void)attr;
    if (arg) op_fim(err->status);
    return 0;
}

// escreve num canal; com resposta, espera por ela (até 2 s)
static int escrever(uint16_t h, uint8_t props, const uint8_t *d, int n)
{
    uint16_t c = s_conn;
    if (c == BLE_HS_CONN_HANDLE_NONE || !h) return BLE_HS_ENOTCONN;
    if (!(props & BLE_GATT_CHR_PROP_WRITE) && (props & BLE_GATT_CHR_PROP_WRITE_NO_RSP))
        return ble_gattc_write_no_rsp_flat(c, h, d, n);
    return ble_gattc_write_flat(c, h, d, n, cb_escrita, NULL);
}

// lista de serviços e canais (só os do tacógrafo, não os padrão)
#define MAX_SVC 6
#define MAX_CHR 16
static struct { uint16_t ini, fim; } s_svc[MAX_SVC];
static int s_n_svc;
static struct { uint16_t def, val; uint8_t props; char uuid[40]; } s_chr[MAX_CHR];
static int s_n_chr;
static uint16_t s_dsc_achado;

static bool uuid_padrao(const ble_uuid_t *u)
{
    return u->type == BLE_UUID_TYPE_16;   // 1800, 1801, 180A, 180F...
}

static int cb_svc(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_svc *svc, void *arg)
{
    (void)conn; (void)arg;
    if (err->status == 0) {
        char u[BLE_UUID_STR_LEN];
        ESP_LOGI(TAG, "serviço %s (%d-%d)", ble_uuid_to_str(&svc->uuid.u, u), svc->start_handle, svc->end_handle);
        if (!uuid_padrao(&svc->uuid.u) && s_n_svc < MAX_SVC) {
            s_svc[s_n_svc].ini = svc->start_handle;
            s_svc[s_n_svc].fim = svc->end_handle;
            s_n_svc++;
        }
        return 0;
    }
    op_fim(err->status == BLE_HS_EDONE ? 0 : err->status);
    return 0;
}

static int cb_chr(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_chr *chr, void *arg)
{
    (void)conn; (void)arg;
    if (err->status == 0) {
        if (s_n_chr < MAX_CHR) {
            s_chr[s_n_chr].def = chr->def_handle;
            s_chr[s_n_chr].val = chr->val_handle;
            s_chr[s_n_chr].props = chr->properties;
            ble_uuid_to_str(&chr->uuid.u, s_chr[s_n_chr].uuid);
            for (char *p = s_chr[s_n_chr].uuid; *p; p++) *p = (char)tolower((unsigned char)*p);
            ESP_LOGI(TAG, "  canal %s val %d props %02x", s_chr[s_n_chr].uuid, chr->val_handle, chr->properties);
            s_n_chr++;
        }
        return 0;
    }
    op_fim(err->status == BLE_HS_EDONE ? 0 : err->status);
    return 0;
}

static int cb_dsc(uint16_t conn, const struct ble_gatt_error *err, uint16_t chr_val, const struct ble_gatt_dsc *dsc, void *arg)
{
    (void)conn; (void)chr_val; (void)arg;
    if (err->status == 0) {
        if (ble_uuid_u16(&dsc->uuid.u) == BLE_GATT_DSC_CLT_CFG_UUID16 && !s_dsc_achado) s_dsc_achado = dsc->handle;
        return 0;
    }
    op_fim(err->status == BLE_HS_EDONE ? 0 : err->status);
    return 0;
}

// fim da zona de um canal: até ao canal seguinte ou ao fim do serviço
static uint16_t fim_do_canal(int i)
{
    uint16_t fim = 0xFFFF;
    for (int k = 0; k < s_n_svc; k++)
        if (s_chr[i].def >= s_svc[k].ini && s_chr[i].def <= s_svc[k].fim) fim = s_svc[k].fim;
    for (int k = 0; k < s_n_chr; k++)
        if (s_chr[k].def > s_chr[i].def && s_chr[k].def - 1 < fim) fim = s_chr[k].def - 1;
    return fim;
}

static uint16_t achar_cccd(int i)
{
    s_dsc_achado = 0;
    uint16_t fim = fim_do_canal(i);
    if (fim <= s_chr[i].val) return 0;
    op_limpar();
    if (ble_gattc_disc_all_dscs(s_conn, s_chr[i].val, fim, cb_dsc, NULL) != 0) return 0;
    if (op_esperar(5000) != 0) return 0;
    return s_dsc_achado;
}

static bool erro_de_seguranca(int rc)
{
    return rc == BLE_HS_ATT_ERR(BLE_ATT_ERR_INSUFFICIENT_AUTHEN) ||
           rc == BLE_HS_ATT_ERR(BLE_ATT_ERR_INSUFFICIENT_ENC) ||
           rc == BLE_HS_ATT_ERR(BLE_ATT_ERR_INSUFFICIENT_KEY_SZ) ||
           rc == BLE_HS_ATT_ERR(BLE_ATT_ERR_INSUFFICIENT_AUTHOR);
}

// 0.3.1: como o telefone, só pede o emparelhamento/cifra quando o tacógrafo o exige
static bool pedir_seguranca(int motivo)
{
    if (s_cifrado) return true;
    char m[64];
    snprintf(m, sizeof m, "a emparelhar (pedido %d)", motivo);
    fase(m);
    snprintf(m, sizeof m, "a emparelhar (%d): tacógrafo em Emparelhamento", motivo);
    mudar_estado(E_LIGANDO, m);
    int rc = ble_gap_security_initiate(s_conn);
    if (rc == BLE_HS_EALREADY) {
        // já está a cifrar (o tacógrafo pediu): espera
    } else if (rc != 0) {
        char d[64];
        snprintf(d, sizeof d, "emparelhar não começou (%d)", rc);
        fase(d);
        return false;
    }
    // até 90 s: dá tempo de confirmar o código com OK no tacógrafo
    for (int i = 0; i < 900 && !s_cifrado && s_conn != BLE_HS_CONN_HANDLE_NONE; i++)
        vTaskDelay(pdMS_TO_TICKS(100));
    return s_cifrado;
}

static bool subscrever(uint16_t cccd, uint8_t props)
{
    if (!cccd) return false;
    uint8_t v[2] = {(props & BLE_GATT_CHR_PROP_NOTIFY) ? 0x01 : 0x02, 0x00};
    for (int t = 0; t < 2; t++) {
        op_limpar();
        if (ble_gattc_write_flat(s_conn, cccd, v, 2, cb_escrita, (void *)1) != 0) return false;
        int rc = op_esperar(5000);
        if (rc == 0) return true;
        ESP_LOGW(TAG, "ligar avisos: %d", rc);
        if (t == 0 && erro_de_seguranca(rc) && pedir_seguranca(rc - BLE_HS_ERR_ATT_BASE)) continue;
        char d[64];
        snprintf(d, sizeof d, "ligar avisos falhou (%d)", rc);
        fase(d);
        return false;
    }
    return false;
}

// procura os canais e liga os avisos; devolve false se não deu
static bool preparar_canais(void)
{
    s_n_svc = s_n_chr = 0;
    s_h_fifo = s_h_fifo_cccd = s_h_cred = s_h_cred_cccd = 0;
    fase("a ler os serviços");
    op_limpar();
    if (ble_gattc_disc_all_svcs(s_conn, cb_svc, NULL) != 0 || op_esperar(8000) != 0) return false;
    fase("a ler os canais");
    for (int k = 0; k < s_n_svc; k++) {
        if (s_conn == BLE_HS_CONN_HANDLE_NONE) return false;
        op_limpar();
        if (ble_gattc_disc_all_chrs(s_conn, s_svc[k].ini, s_svc[k].fim, cb_chr, NULL) != 0) return false;
        if (op_esperar(8000) != 0) return false;
    }
    int i_fifo = -1, i_cred = -1;
    for (int i = 0; i < s_n_chr; i++) {
        if (!strcmp(s_chr[i].uuid, UUID_FIFO)) i_fifo = i;
        if (!strcmp(s_chr[i].uuid, UUID_CREDITOS)) i_cred = i;
    }
    if (i_fifo < 0 || i_cred < 0) {
        char d[64];
        snprintf(d, sizeof d, "sem canal de diagnóstico (%d serv.)", s_n_svc);
        fase(d);
        return false;
    }
    fase("a ligar os avisos");
    s_h_fifo = s_chr[i_fifo].val;  s_p_fifo = s_chr[i_fifo].props;
    s_h_cred = s_chr[i_cred].val;  s_p_cred = s_chr[i_cred].props;
    s_h_cred_cccd = achar_cccd(i_cred);
    s_h_fifo_cccd = achar_cccd(i_fifo);
    // se a procura dos descritores não deu, o habitual é logo a seguir ao valor
    if (!s_h_cred_cccd) s_h_cred_cccd = s_h_cred + 1;
    if (!s_h_fifo_cccd) s_h_fifo_cccd = s_h_fifo + 1;
    if (!subscrever(s_h_cred_cccd, s_p_cred)) ESP_LOGW(TAG, "avisos dos créditos não ligaram");
    if (!subscrever(s_h_fifo_cccd, s_p_fifo)) return false;
    return true;
}

// ------------------------------------------------------------------ GAP (procura, ligação, emparelhamento)

#define MAX_VISTOS 16
static ble_addr_t s_vistos[MAX_VISTOS];
static int s_n_vistos = 0;

static bool ja_visto(const ble_addr_t *a)
{
    for (int i = 0; i < s_n_vistos; i++) if (!ble_addr_cmp(&s_vistos[i], a)) return true;
    if (s_n_vistos < MAX_VISTOS) s_vistos[s_n_vistos++] = *a;
    return false;
}

static int gap_ev(struct ble_gap_event *ev, void *arg);

static void ligar_a(const ble_addr_t *a)
{
    char m[18];
    mac_txt(a, m);
    mudar_estado(E_LIGANDO, m);
    s_cifrado = false;
    int rc = ble_gap_connect(s_own_addr_type, a, 15000, NULL, gap_ev, NULL);
    if (rc != 0) {
        ESP_LOGW(TAG, "ble_gap_connect %d", rc);
        s_ocupado = false;
        tentar_daqui(5);
    }
}

static int gap_ev(struct ble_gap_event *ev, void *arg)
{
    (void)arg;
    struct ble_gap_conn_desc desc;
    char m[18];
    switch (ev->type) {
    case BLE_GAP_EVENT_DISC: {
        struct ble_hs_adv_fields f;
        if (ble_hs_adv_parse_fields(&f, ev->disc.data, ev->disc.length_data) != 0) return 0;
        char nome[40] = "";
        if (f.name && f.name_len) {
            int n = f.name_len < sizeof nome - 1 ? f.name_len : (int)sizeof nome - 1;
            memcpy(nome, f.name, n);
            nome[n] = 0;
        }
        bool e_alvo = s_tem_alvo && !ble_addr_cmp(&ev->disc.addr, &s_alvo);
        int rssi = ev->disc.rssi;
        if (nome[0] && !ja_visto(&ev->disc.addr)) {
            mac_txt(&ev->disc.addr, m);
            placa_linha("$GB,VIS,%s,%s (%d dBm)", m, nome, rssi);
        }
        if (s_achado) return 0;
        if (e_alvo) {
            // o tacógrafo já conhecido: liga logo
            ESP_LOGI(TAG, "tacógrafo conhecido encontrado: %s", nome);
            s_achado = true;
            s_achado_addr = ev->disc.addr;
            ble_gap_disc_cancel();
            ligar_a(&s_achado_addr);
        } else if (!s_tem_alvo && nome[0] && parece_tacografo(nome) && rssi > s_cand_rssi) {
            // 0.3.3: num parque há outros camiões; fica com o tacógrafo de sinal
            // mais forte (o da cabine, a 1 m) e decide no fim da procura
            s_cand_rssi = rssi;
            s_cand_addr = ev->disc.addr;
            snprintf(s_cand_nome, sizeof s_cand_nome, "%s", nome);
        }
        return 0;
    }
    case BLE_GAP_EVENT_DISC_COMPLETE:
        if (!s_achado) {
            if (s_cand_rssi >= RSSI_CABINE) {
                ESP_LOGI(TAG, "tacógrafo mais perto: %s (%d dBm)", s_cand_nome, s_cand_rssi);
                s_achado = true;
                s_achado_addr = s_cand_addr;
                ligar_a(&s_achado_addr);
                return 0;
            }
            s_ocupado = false;
            if (s_cand_rssi > -127) {
                char d[80];
                snprintf(d, sizeof d, "só tacógrafos longe: %s (%d dBm)", s_cand_nome, s_cand_rssi);
                mudar_estado(E_SEMALVO, d);
            } else if (s_tem_alvo) {
                mudar_estado(E_SEMALVO, "o seu tacógrafo não está visível");
            } else {
                mudar_estado(E_SEMALVO, "nenhum DTCO visível");
            }
            tentar_daqui(10);
        }
        return 0;

    case BLE_GAP_EVENT_CONNECT:
        if (ev->connect.status != 0) {
            s_ocupado = false;
            s_falhas++;
            mudar_estado(E_ERRO, "o tacógrafo não aceitou a ligação");
            tentar_daqui(s_falhas < 5 ? 5 : 30);
            return 0;
        }
        s_conn = ev->connect.conn_handle;
        s_ligado_desde = esp_timer_get_time();
        fase("ligado");
        mudar_estado(E_LIGANDO, "ligado, a abrir os canais");
        // 0.3.1: o emparelhamento só se pede se o tacógrafo o exigir (ver subscrever)
        return 0;

    case BLE_GAP_EVENT_ENC_CHANGE:
        if (ev->enc_change.status == 0) {
            s_cifrado = true;
            if (ble_gap_conn_find(ev->enc_change.conn_handle, &desc) == 0) alvo_guardar(&desc.peer_id_addr);
            ESP_LOGI(TAG, "ligação cifrada");
        } else {
            ESP_LOGW(TAG, "cifrar falhou %d", ev->enc_change.status);
            {
                char d[64];
                snprintf(d, sizeof d, "emparelhar falhou (%d)", ev->enc_change.status);
                fase(d);
            }
            // a chave guardada já não serve (o tacógrafo esqueceu-nos): apaga e volta a emparelhar
            if (ble_gap_conn_find(ev->enc_change.conn_handle, &desc) == 0)
                ble_store_util_delete_peer(&desc.peer_id_addr);
            // 0.3.4: tempo esgotado (o tacógrafo ignorou o pedido nesta ligação):
            // volta a ligar já, numa ligação nova, como faz o telefone
            if (ev->enc_change.status == BLE_HS_ETIMEOUT) s_religar_ja = true;
            mudar_estado(E_ERRO, "emparelhar falhou: pôr o tacógrafo em Emparelhamento");
            ble_gap_terminate(ev->enc_change.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        }
        return 0;

    case BLE_GAP_EVENT_PASSKEY_ACTION: {
        struct ble_sm_io io = {0};
        io.action = ev->passkey.params.action;
        {
            char d[40];
            snprintf(d, sizeof d, "código pedido (tipo %d)", io.action);
            fase(d);
        }
        if (io.action == BLE_SM_IOACT_NUMCMP) {
            // o mesmo código aparece no tacógrafo: confirma-se lá com OK
            placa_linha("$GB,NUM,%06lu", (unsigned long)ev->passkey.params.numcmp);
            mudar_estado(E_LIGANDO, "confirme o código no tacógrafo (OK)");
            io.numcmp_accept = 1;
            ble_sm_inject_io(ev->passkey.conn_handle, &io);
        } else if (io.action == BLE_SM_IOACT_DISP) {
            io.passkey = esp_random() % 1000000;
            placa_linha("$GB,NUM,%06lu", (unsigned long)io.passkey);
            mudar_estado(E_LIGANDO, "escreva este código no tacógrafo");
            ble_sm_inject_io(ev->passkey.conn_handle, &io);
        } else if (io.action == BLE_SM_IOACT_INPUT) {
            s_pin_conn = ev->passkey.conn_handle;
            s_pin_pendente = true;
            if (ble_gap_conn_find(ev->passkey.conn_handle, &desc) == 0) mac_txt(&desc.peer_id_addr, m);
            else strcpy(m, "?");
            mudar_estado(E_PIN, "escrever o código do tacógrafo");
            placa_linha("$GB,PIN?,%s", m);
        }
        return 0;
    }

    case BLE_GAP_EVENT_REPEAT_PAIRING:
        // já havia uma chave antiga deste tacógrafo: apaga e emparelha de novo
        if (ble_gap_conn_find(ev->repeat_pairing.conn_handle, &desc) == 0)
            ble_store_util_delete_peer(&desc.peer_id_addr);
        return BLE_GAP_REPEAT_PAIRING_RETRY;

    case BLE_GAP_EVENT_NOTIFY_RX: {
        static uint8_t b[512];
        uint16_t n = OS_MBUF_PKTLEN(ev->notify_rx.om);
        if (n > sizeof b) n = sizeof b;
        if (os_mbuf_copydata(ev->notify_rx.om, 0, n, b) == 0) rx(ev->notify_rx.attr_handle, b, n);
        return 0;
    }

    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "MTU %d", ev->mtu.value);
        return 0;

    case BLE_GAP_EVENT_DISCONNECT: {
        int r = ev->disconnect.reason;
        s_conn = BLE_HS_CONN_HANDLE_NONE;
        s_pronto = false;
        s_cifrado = false;
        s_a_preparar_falhou = false;
        s_pin_pendente = false;
        s_ocupado = false;
        s_creditos = -1;
        s_op_rc = BLE_HS_ENOTCONN;
        xSemaphoreGive(s_op);      // solta quem estiver à espera
        xSemaphoreGive(s_resp);
        char d[96];
        if (s_fase[0]) snprintf(d, sizeof d, "caiu (%d): %s", r, s_fase);
        else snprintf(d, sizeof d, "ligação fechada (%d)", r);
        mudar_estado(E_ERRO, d);
        s_fase[0] = 0;
        if (s_religar_ja) {
            s_religar_ja = false;
            tentar_daqui(1);
        } else {
            s_falhas++;
            tentar_daqui(s_falhas < 5 ? 5 : 30);
        }
        return 0;
    }
    default:
        return 0;
    }
}

static void comecar_procura(void)
{
    s_n_vistos = 0;
    s_achado = false;
    s_cand_rssi = -127;
    s_cand_nome[0] = 0;
    mudar_estado(E_PROCURA, "");
    struct ble_gap_disc_params p = {0};
    p.passive = 0;               // ativa: o nome costuma vir na resposta à procura
    p.filter_duplicates = 0;     // o nome pode chegar no 2.º pacote
    int rc = ble_gap_disc(s_own_addr_type, 8000, &p, gap_ev, NULL);
    if (rc != 0) {
        ESP_LOGW(TAG, "ble_gap_disc %d", rc);
        s_ocupado = false;
        tentar_daqui(5);
    }
}

static void responder_pin(const char *digitos)
{
    if (!s_pin_pendente || !digitos[0]) return;
    struct ble_sm_io io = {0};
    io.action = BLE_SM_IOACT_INPUT;
    io.passkey = (uint32_t)strtoul(digitos, NULL, 10);
    ble_sm_inject_io(s_pin_conn, &io);
    s_pin_pendente = false;
    mudar_estado(E_LIGANDO, "código enviado");
}

static void on_sync(void)
{
    ble_hs_util_ensure_addr(0);
    ble_hs_id_infer_auto(0, &s_own_addr_type);
    s_sincronizado = true;
    ESP_LOGI(TAG, "Bluetooth LE pronto");
}

static void on_reset(int r)
{
    s_sincronizado = false;
    ESP_LOGW(TAG, "Bluetooth LE reiniciou (%d)", r);
}

static void tarefa_host(void *a)
{
    (void)a;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

// ------------------------------------------------------------------ pedidos de dados

static bool pedir_did(uint16_t did)
{
    uint8_t req[5] = {0x01, 0x01, 0x22, (uint8_t)(did >> 8), (uint8_t)did};
    const uint8_t *p = s_hdr ? req : req + 2;
    int n = s_hdr ? 5 : 3;
    xSemaphoreTake(s_resp, 0);   // limpa uma resposta antiga
    s_ult_did = did;
    if (escrever(s_h_fifo, s_p_fifo, p, n) != 0) return false;
    return xSemaphoreTake(s_resp, pdMS_TO_TICKS(3000)) == pdTRUE && s_conn != BLE_HS_CONN_HANDLE_NONE;
}

static void tarefa_tacho(void *a)
{
    (void)a;
    while (true) {
        // espera a ligação
        if (s_conn == BLE_HS_CONN_HANDLE_NONE || s_pronto || s_a_preparar_falhou) {
            if (s_pronto && s_conn != BLE_HS_CONN_HANDLE_NONE) {
                // uma volta de pedidos: o estado (F903) a cada 4, a velocidade (F902) a cada 2
                int respondidos = 0;
                for (size_t k = 0; k < N_DIDS && s_pronto; k++) {
                    uint16_t lista[3];
                    int nl = 0;
                    if (k > 0 && k % 4 == 0) lista[nl++] = 0xF903;
                    if (k > 0 && k % 2 == 0 && DIDS[k] != 0xF902) lista[nl++] = 0xF902;
                    lista[nl++] = DIDS[k];
                    for (int j = 0; j < nl && s_pronto; j++) {
                        size_t idx = 0;
                        for (; idx < N_DIDS; idx++) if (DIDS[idx] == lista[j]) break;
                        if (idx < N_DIDS && s_recusado[idx]) continue;
                        vTaskDelay(pdMS_TO_TICKS(1000));   // o DTCO responde em ~1 s
                        if (pedir_did(lista[j])) { respondidos++; continue; }
                        if (respondidos == 0 && k == 0) {
                            // sem resposta ao 1.º pedido: tenta com/sem cabeçalho de pacote
                            s_hdr = !s_hdr;
                            ESP_LOGW(TAG, "sem resposta: a tentar %s cabeçalho", s_hdr ? "com" : "sem");
                            if (pedir_did(lista[j])) { respondidos++; continue; }
                            mudar_estado(E_LIGADO, "o tacógrafo não responde aos pedidos");
                            vTaskDelay(pdMS_TO_TICKS(10000));
                            break;
                        }
                    }
                }
                if (respondidos) mudar_estado(E_LIGADO, "a receber dados");
                vTaskDelay(pdMS_TO_TICKS(1000));
            } else {
                vTaskDelay(pdMS_TO_TICKS(200));
            }
            continue;
        }
        // 0.3.5: sem chave guardada deste tacógrafo, pede o emparelhamento logo a
        // seguir à ligação (como o telefone), antes de ler os canais: o DTCO
        // ignorava o pedido feito ~8 s depois (erro 13)
        {
            struct ble_gap_conn_desc dsc;
            struct ble_store_key_sec k = {0};
            struct ble_store_value_sec v;
            bool tem_chave = false;
            if (ble_gap_conn_find(s_conn, &dsc) == 0) {
                k.peer_addr = dsc.peer_id_addr;
                tem_chave = ble_store_read_peer_sec(&k, &v) == 0;
            }
            if (!tem_chave && !s_cifrado) {
                if (!pedir_seguranca(0)) {
                    if (s_conn != BLE_HS_CONN_HANDLE_NONE) {
                        s_a_preparar_falhou = true;
                        ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
                    }
                    continue;
                }
            }
        }
        // 0.3.4: o tacógrafo em "estabel. ligação" pode ser ele a pedir o
        // emparelhamento logo a seguir à ligação; dá-lhe 4 s antes de abrir os canais
        fase("à espera do tacógrafo");
        for (int i = 0; i < 40 && !s_cifrado && s_conn != BLE_HS_CONN_HANDLE_NONE && !s_pin_pendente; i++)
            vTaskDelay(pdMS_TO_TICKS(100));
        while (s_pin_pendente && s_conn != BLE_HS_CONN_HANDLE_NONE) vTaskDelay(pdMS_TO_TICKS(200));
        if (s_conn == BLE_HS_CONN_HANDLE_NONE) continue;
        // ligada: prepara os canais
        mudar_estado(E_LIGANDO, "a abrir os canais");
        ble_gattc_exchange_mtu(s_conn, NULL, NULL);
        vTaskDelay(pdMS_TO_TICKS(300));
        if (!preparar_canais()) {
            // desliga uma vez e espera que a ligação caia (não tenta de novo na mesma ligação)
            s_a_preparar_falhou = true;
            if (s_conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
            continue;
        }
        {
            struct ble_gap_conn_desc dsc;
            if (ble_gap_conn_find(s_conn, &dsc) == 0) alvo_guardar(&dsc.peer_id_addr);
        }
        fase("a pedir créditos");
        // dá créditos ao tacógrafo (sem créditos ele não manda dados)
        s_creditos = -1;
        static const uint8_t dois = 0x02;
        escrever(s_h_cred, s_p_cred, &dois, 1);
        for (int i = 0; i < 30 && s_creditos < 0 && s_conn != BLE_HS_CONN_HANDLE_NONE; i++)
            vTaskDelay(pdMS_TO_TICKS(100));
        if (s_conn == BLE_HS_CONN_HANDLE_NONE) continue;
        s_falhas = 0;
        s_hdr = true;
        char m[18];
        mac_txt(&s_alvo, m);
        mudar_estado(E_LIGADO, m);
        fase("a receber dados");
        s_pronto = true;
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

static void desligar(void)
{
    if (s_conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
    if (ble_gap_disc_active()) ble_gap_disc_cancel();
    if (ble_gap_conn_active()) ble_gap_conn_cancel();
}

static void comando(char *l)
{
    if (strncmp(l, "$GB,", 4) != 0) return;
    if (rede_comando(l)) return;
#if !USAR_BLE_TACHO
    return;   // sem Bluetooth: os botões do tacógrafo (PIN, procurar, esquecer) não fazem nada
#endif
    char *c = l + 4;
    if (!strncmp(c, "PIN,", 4)) {
        responder_pin(c + 4);
    } else if (!strncmp(c, "MAC,", 4)) {
        ble_addr_t a;
        if (txt_mac(c + 4, &a)) {
            alvo_guardar(&a);
            desligar();
            s_ocupado = false;
            tentar_daqui(1);
        }
    } else if (!strcmp(c, "ESQ")) {
        desligar();
        ble_store_clear();
        alvo_esquecer();
        s_ocupado = false;
        mudar_estado(E_SEMALVO, "tacógrafo esquecido");
        tentar_daqui(2);
    } else if (!strcmp(c, "PROC")) {
        if (s_conn == BLE_HS_CONN_HANDLE_NONE) {
            if (ble_gap_disc_active()) ble_gap_disc_cancel();
            if (ble_gap_conn_active()) ble_gap_conn_cancel();
            s_ocupado = false;
            tentar_daqui(0);
        }
    } else if (!strncmp(c, "ENV,", 4)) {
        if (!s_pronto) return;
        static uint8_t b[256];
        int n = 0;
        for (const char *h = c + 4; h[0] && h[1] && n < (int)sizeof b; h += 2) {
            int x = hex_val(h[0]), z = hex_val(h[1]);
            if (x < 0 || z < 0) break;
            b[n++] = (uint8_t)(x << 4 | z);
        }
        if (n) escrever(s_h_fifo, s_p_fifo, b, n);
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
    bool direto = true;   // com tacógrafo conhecido, alterna: ligar direto / procurar
    while (true) {
        int64_t agora = esp_timer_get_time();
        if (s_sincronizado && s_conn == BLE_HS_CONN_HANDLE_NONE && !s_ocupado && !s_pin_pendente &&
            agora >= s_proxima_tentativa) {
            s_ocupado = true;
            if (s_tem_alvo && direto) {
                s_achado = true;
                ligar_a(&s_alvo);
            } else {
                comecar_procura();
            }
            if (s_tem_alvo) direto = !direto;
        }
        // ligado mas sem cifrar há mais de 60 s (código não confirmado): desiste e tenta de novo
        if (s_conn != BLE_HS_CONN_HANDLE_NONE && !s_pronto && !s_pin_pendente &&
            agora - s_ligado_desde > 120000000) {
            fase("demorou demais a abrir os canais");
            ESP_LOGW(TAG, "emparelhamento parado: a desligar");
            ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
            s_ligado_desde = agora;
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

// ------------------------------------------------------------------ dados pelo telefone (0.4.0)

static char s_tel_buf[3072];
static int s_tel_n;

static esp_err_t tel_evento(esp_http_client_event_t *ev)
{
    if (ev->event_id == HTTP_EVENT_ON_DATA && ev->data_len > 0) {
        int k = ev->data_len;
        if (s_tel_n + k > (int)sizeof s_tel_buf - 1) k = (int)sizeof s_tel_buf - 1 - s_tel_n;
        if (k > 0) { memcpy(s_tel_buf + s_tel_n, ev->data, k); s_tel_n += k; }
    }
    return ESP_OK;
}

// pede os dados à app; devolve -1 (não responde), 0 (sem dados do tacógrafo) ou o nº de dados
static int ler_telefone(const char *ip, bool *app_ligada)
{
    char url[48];
    snprintf(url, sizeof url, "http://%s:%d/", ip, TEL_PORTA);
    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 1500,
        .event_handler = tel_evento,
        .disable_auto_redirect = true,
    };
    s_tel_n = 0;
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return -1;
    esp_err_t e = esp_http_client_perform(c);
    int st = e == ESP_OK ? esp_http_client_get_status_code(c) : -1;
    esp_http_client_cleanup(c);
    if (st != 200) return -1;
    s_tel_buf[s_tel_n] = 0;
    int n = 0;
    *app_ligada = false;
    for (char *l = strtok(s_tel_buf, "\n"); l; l = strtok(NULL, "\n")) {
        size_t len = strlen(l);
        if (len && l[len - 1] == '\r') l[--len] = 0;
        if (!strncmp(l, "TG,1,", 5)) { *app_ligada = l[5] == '1'; continue; }
        if (strncmp(l, "TD,", 3) != 0) continue;
        // TD,<did>,<hex>,<idade>  ->  $GB,TD,<did>,<hex>
        char *a = strchr(l + 3, ','), *b = a ? strchr(a + 1, ',') : NULL;
        if (!a) continue;
        if (b) *b = 0;
        placa_linha("$GB,TD,%s", l + 3);
        n++;
    }
    return n;
}

static void tarefa_telefone(void *arg)
{
    (void)arg;
    int ult = -2;           // último resultado mostrado
    int falhas = 0;
    mudar_estado(E_SEMALVO, "à espera da app TacoGuard no telefone");
    while (true) {
        char ip[20];
        bool ligada = false;
        int r = -1;
        if (rede_gateway(ip, sizeof ip)) r = ler_telefone(ip, &ligada);
        if (r < 0 && ++falhas < 5) {          // uma falha solta não muda o estado
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        }
        if (r >= 0) falhas = 0;
        int cod = r > 0 ? 2 : (r == 0 ? (ligada ? 1 : 0) : -1);
        if (cod != ult) {
            ult = cod;
            if (cod == 2) mudar_estado(E_LIGADO, "pelo telefone (app TacoGuard)");
            else if (cod == 1) mudar_estado(E_LIGANDO, "a app está a ligar ao tacógrafo");
            else if (cod == 0) mudar_estado(E_SEMALVO, "a app TacoGuard não está ligada ao tacógrafo");
            else mudar_estado(E_SEMALVO, "a app TacoGuard do telefone não responde");
        }
        vTaskDelay(pdMS_TO_TICKS(2000));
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
    s_op = xSemaphoreCreateBinary();
    s_resp = xSemaphoreCreateBinary();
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

    // Wi-Fi e internet para a placa grande (o rádio é partilhado com o Bluetooth)
    rede_iniciar();

#if USAR_BLE_TACHO
    // Bluetooth LE (NimBLE)
    ESP_ERROR_CHECK(nimble_port_init());
    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    // o tacógrafo e o GuardBox mostram o mesmo código: "comparação numérica"
    // 0.3.2: ecrã + teclado, como o telefone (com o telefone o DTCO usa a
    // comparação de código; se pedir para escrever um código, abre o teclado)
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_KEYBOARD_DISP;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_store_config_init();
    ble_att_set_preferred_mtu(247);

    alvo_carregar();
    if (s_tem_alvo) {
        char m[18];
        mac_txt(&s_alvo, m);
        ESP_LOGI(TAG, "tacógrafo guardado: %s", m);
    }
    tentar_daqui(1);

    nimble_port_freertos_init(tarefa_host);
    xTaskCreate(tarefa_tacho, "tacho", 4096, NULL, 8, NULL);
#else
    esp_bt_controller_mem_release(ESP_BT_MODE_BTDM);   // memória do Bluetooth para as ligações seguras
    xTaskCreate(tarefa_telefone, "telefone", 6144, NULL, 8, NULL);
#endif
    xTaskCreate(tarefa_uart, "uart", 4096, NULL, 10, NULL);
    xTaskCreate(tarefa_controlo, "controlo", 4096, NULL, 9, NULL);
}
