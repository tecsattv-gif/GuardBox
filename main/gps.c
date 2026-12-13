// GuardBox - leitura do GPS u-blox MAX-M10S pela UART (NMEA) + configuracao UBX.
#include "gps.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"

static const char *TAG = "gps";

#define GPS_UART       CONFIG_GUARDBOX_GPS_UART_NUM
#define GPS_TX         CONFIG_GUARDBOX_GPS_TX_PIN
#define GPS_RX         CONFIG_GUARDBOX_GPS_RX_PIN
#define GPS_BAUD_INIT  9600     // padrao de fabrica do M10 (nao guarda configuracoes)
#define GPS_BAUD_FAST  115200
#undef LINE_MAX
#define LINE_MAX       128

static gps_data_t s_data;
static SemaphoreHandle_t s_lock;

// ---------------------------------------------------------------- UBX

// Chaves CFG-VALSET do u-blox M10
#define KEY_UART1_BAUDRATE   0x40520001u  // U4
#define KEY_RATE_MEAS        0x30210001u  // U2 (ms)
#define KEY_NAVSPG_DYNMODEL  0x20110021u  // E1 (4 = automovel)
#define KEY_SIGNAL_GAL_ENA   0x1031001fu  // L
#define KEY_SIGNAL_BDS_ENA   0x10310022u  // L
#define KEY_SIGNAL_GLO_ENA   0x10310025u  // L
#define KEY_MSG_NMEA_GSV     0x209100c5u  // U1 (UART1)
#define KEY_MSG_NMEA_GSA     0x209100c0u
#define KEY_MSG_NMEA_GLL     0x209100cau
#define KEY_MSG_NMEA_VTG     0x209100b1u

typedef struct {
    uint8_t buf[96];
    int len;
} ubx_msg_t;

static void ubx_begin_valset(ubx_msg_t *m)
{
    m->len = 0;
    m->buf[m->len++] = 0xB5;
    m->buf[m->len++] = 0x62;
    m->buf[m->len++] = 0x06;  // CFG
    m->buf[m->len++] = 0x8A;  // VALSET
    m->buf[m->len++] = 0;     // len lo (preenchido no fim)
    m->buf[m->len++] = 0;     // len hi
    m->buf[m->len++] = 0x00;  // version
    m->buf[m->len++] = 0x01;  // layers: RAM
    m->buf[m->len++] = 0x00;  // reserved
    m->buf[m->len++] = 0x00;
}

static void ubx_add(ubx_msg_t *m, uint32_t key, uint32_t value)
{
    int size;
    switch ((key >> 28) & 0x7) {
        case 1: case 2: size = 1; break;  // L / U1 / E1
        case 3: size = 2; break;
        case 4: size = 4; break;
        default: size = 8; break;
    }
    for (int i = 0; i < 4; i++) m->buf[m->len++] = (key >> (8 * i)) & 0xFF;
    for (int i = 0; i < size; i++) m->buf[m->len++] = (i < 4) ? ((value >> (8 * i)) & 0xFF) : 0;
}

static void ubx_send(ubx_msg_t *m)
{
    uint16_t payload_len = m->len - 6;
    m->buf[4] = payload_len & 0xFF;
    m->buf[5] = payload_len >> 8;
    uint8_t ck_a = 0, ck_b = 0;
    for (int i = 2; i < m->len; i++) {
        ck_a += m->buf[i];
        ck_b += ck_a;
    }
    m->buf[m->len++] = ck_a;
    m->buf[m->len++] = ck_b;
    uart_write_bytes(GPS_UART, (const char *)m->buf, m->len);
    uart_wait_tx_done(GPS_UART, pdMS_TO_TICKS(200));
}

static void gps_configure(void)
{
    ubx_msg_t m;

    // 1) A 9600: menos frases NMEA e mudar para 115200
    ubx_begin_valset(&m);
    ubx_add(&m, KEY_MSG_NMEA_GSV, 0);
    ubx_add(&m, KEY_MSG_NMEA_GSA, 0);
    ubx_add(&m, KEY_MSG_NMEA_GLL, 0);
    ubx_add(&m, KEY_MSG_NMEA_VTG, 0);
    ubx_add(&m, KEY_UART1_BAUDRATE, GPS_BAUD_FAST);
    ubx_send(&m);
    vTaskDelay(pdMS_TO_TICKS(150));
    uart_set_baudrate(GPS_UART, GPS_BAUD_FAST);
    vTaskDelay(pdMS_TO_TICKS(150));

    // Se o GPS ja estava a 115200 (reinicio so da placa), repete a 115200
    ubx_send(&m);
    vTaskDelay(pdMS_TO_TICKS(100));

    // 2) Frequencia, modo automovel e constelacoes
    ubx_begin_valset(&m);
    ubx_add(&m, KEY_RATE_MEAS, 1000 / CONFIG_GUARDBOX_GPS_RATE_HZ);
    ubx_add(&m, KEY_NAVSPG_DYNMODEL, 4);
    ubx_add(&m, KEY_SIGNAL_GAL_ENA, 1);
    ubx_add(&m, KEY_SIGNAL_GLO_ENA, 1);
    ubx_add(&m, KEY_SIGNAL_BDS_ENA, 1);
    ubx_send(&m);

    ESP_LOGI(TAG, "GPS configurado: %d baud, %d Hz, modo automovel",
             GPS_BAUD_FAST, CONFIG_GUARDBOX_GPS_RATE_HZ);
}

// ---------------------------------------------------------------- NMEA

static bool nmea_checksum_ok(const char *line)
{
    const char *star = strchr(line, '*');
    if (line[0] != '$' || !star || strlen(star) < 3) return false;
    uint8_t sum = 0;
    for (const char *p = line + 1; p < star; p++) sum ^= (uint8_t)*p;
    return sum == (uint8_t)strtol(star + 1, NULL, 16);
}

// Divide por virgulas (campos vazios mantidos). Devolve n de campos.
static int nmea_split(char *line, char **f, int max)
{
    char *star = strchr(line, '*');
    if (star) *star = '\0';
    int n = 0;
    f[n++] = line;
    for (char *p = line; *p && n < max; p++) {
        if (*p == ',') {
            *p = '\0';
            f[n++] = p + 1;
        }
    }
    return n;
}

static double nmea_coord(const char *v, const char *hemi)
{
    if (!*v) return 0;
    double raw = atof(v);
    int deg = (int)(raw / 100);
    double res = deg + (raw - deg * 100) / 60.0;
    if (*hemi == 'S' || *hemi == 'W') res = -res;
    return res;
}

static void parse_rmc(char **f, int n)
{
    // $xxRMC,time,status,lat,N,lon,E,spd_kn,course,date,...
    if (n < 10) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_data.valid = (f[2][0] == 'A');
    if (strlen(f[1]) >= 6) {
        s_data.hour = (f[1][0] - '0') * 10 + (f[1][1] - '0');
        s_data.min  = (f[1][2] - '0') * 10 + (f[1][3] - '0');
        s_data.sec  = (f[1][4] - '0') * 10 + (f[1][5] - '0');
    }
    if (strlen(f[9]) == 6) {
        s_data.day   = (f[9][0] - '0') * 10 + (f[9][1] - '0');
        s_data.month = (f[9][2] - '0') * 10 + (f[9][3] - '0');
        s_data.year  = 2000 + (f[9][4] - '0') * 10 + (f[9][5] - '0');
    }
    if (s_data.valid) {
        s_data.lat = nmea_coord(f[3], f[4]);
        s_data.lon = nmea_coord(f[5], f[6]);
        s_data.speed_kmh = atof(f[7]) * 1.852f;
        if (*f[8]) s_data.course_deg = atof(f[8]);
    } else {
        s_data.speed_kmh = 0;
    }
    s_data.last_update_us = esp_timer_get_time();
    xSemaphoreGive(s_lock);
}

static void parse_gga(char **f, int n)
{
    // $xxGGA,time,lat,N,lon,E,quality,sats,hdop,...
    if (n < 9) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_data.fix_quality = atoi(f[6]);
    s_data.sats = atoi(f[7]);
    s_data.hdop = *f[8] ? atof(f[8]) : 99.9f;
    xSemaphoreGive(s_lock);
}

static volatile uint32_t s_bytes = 0;       // bytes recebidos do GPS
static volatile uint32_t s_frases_ok = 0;   // frases NMEA com checksum certo
static int s_baud_atual = GPS_BAUD_INIT;

static void handle_line(char *line)
{
    if (!nmea_checksum_ok(line)) return;
    s_frases_ok++;
    char *f[24];
    int n = nmea_split(line, f, 24);
    if (strlen(f[0]) < 6) return;
    const char *type = f[0] + 3;  // ignora $GP/$GN/$GA...
    if (strcmp(type, "RMC") == 0) parse_rmc(f, n);
    else if (strcmp(type, "GGA") == 0) parse_gga(f, n);
}

// Lê o que chegar durante 'ms' e devolve quantas frases NMEA válidas vieram.
static uint32_t gps_ler_durante(int ms, char *line, int *pos)
{
    uint8_t buf[256];
    uint32_t antes = s_frases_ok;
    int64_t fim = esp_timer_get_time() + (int64_t)ms * 1000;
    while (esp_timer_get_time() < fim) {
        int len = uart_read_bytes(GPS_UART, buf, sizeof(buf), pdMS_TO_TICKS(50));
        if (len > 0) s_bytes += len;
        for (int i = 0; i < len; i++) {
            char c = (char)buf[i];
            if (c == '$') *pos = 0;
            if (c == '\r' || c == '\n') {
                if (*pos > 0) {
                    line[*pos] = '\0';
                    handle_line(line);
                    *pos = 0;
                }
            } else if (*pos < LINE_MAX - 1) {
                line[(*pos)++] = c;
            } else {
                *pos = 0;  // linha longa demais: descarta
            }
        }
    }
    return s_frases_ok - antes;
}

// Procura a velocidade a que o GPS está a falar (o módulo pode vir de fábrica
// a 9600 ou 38400, ou já estar a 115200 se só a placa reiniciou).
static bool s_pinos_trocados = false;

static bool gps_detetar_baud(char *line, int *pos)
{
    static const int bauds[] = {9600, 115200, 38400, 57600, 230400, 4800};
    // tenta primeiro com os pinos normais e depois com TX/RX trocados (se os
    // fios T e R do GPS tiverem sido soldados ao contrário, funciona na mesma)
    for (int troca = 0; troca < 2; troca++) {
    s_pinos_trocados = troca;
    uart_set_pin(GPS_UART, troca ? GPS_RX : GPS_TX, troca ? GPS_TX : GPS_RX,
                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    ESP_LOGI(TAG, "GPS: pinos %s (TX=GPIO%d, RX=GPIO%d)", troca ? "TROCADOS" : "normais",
             troca ? GPS_RX : GPS_TX, troca ? GPS_TX : GPS_RX);
    for (int i = 0; i < (int)(sizeof bauds / sizeof bauds[0]); i++) {
        uart_set_baudrate(GPS_UART, bauds[i]);
        uart_flush_input(GPS_UART);
        *pos = 0;
        uint32_t b0 = s_bytes;
        uint32_t ok = gps_ler_durante(1500, line, pos);
        ESP_LOGI(TAG, "GPS a %d baud: %u bytes, %u frases validas",
                 bauds[i], (unsigned)(s_bytes - b0), (unsigned)ok);
        if (ok > 0) {
            s_baud_atual = bauds[i];
            if (troca) ESP_LOGW(TAG, "GPS so funciona com TX/RX trocados - os fios T e R estao ao contrario (funciona na mesma)");
            return true;
        }
    }
    }
    return false;
}

static void gps_task(void *arg)
{
    char line[LINE_MAX];
    int pos = 0;

    // 1) descobrir a velocidade; se nada responder, repetir de 10 em 10 s
    while (!gps_detetar_baud(line, &pos)) {
        ESP_LOGW(TAG, "GPS nao responde em nenhuma velocidade (%u bytes no total). "
                 "0 bytes = sem energia ou TX/RX trocados; bytes sem frases = fio solto/ruido",
                 (unsigned)s_bytes);
        gps_ler_durante(10000, line, &pos);
    }
    ESP_LOGI(TAG, "GPS encontrado a %d baud", s_baud_atual);

    // 2) configurar (manda primeiro na velocidade atual; o comando muda para 115200)
    if (s_baud_atual != GPS_BAUD_INIT) uart_set_baudrate(GPS_UART, s_baud_atual);
    gps_configure();
    s_baud_atual = GPS_BAUD_FAST;

    // 3) confirmar que continua a falar a 115200; se não, voltar a procurar
    if (gps_ler_durante(2000, line, &pos) == 0) {
        ESP_LOGW(TAG, "GPS nao aceitou 115200 - a procurar de novo");
        while (!gps_detetar_baud(line, &pos)) gps_ler_durante(10000, line, &pos);
        ESP_LOGI(TAG, "GPS fica a %d baud", s_baud_atual);
    }

    // 4) leitura normal, com resumo a cada 10 s
    while (true) {
        uint32_t ok = gps_ler_durante(10000, line, &pos);
        ESP_LOGI(TAG, "GPS: %u frases em 10 s, %d baud, %u bytes no total",
                 (unsigned)ok, s_baud_atual, (unsigned)s_bytes);
    }
}

// ---------------------------------------------------------------- API

void gps_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    memset(&s_data, 0, sizeof(s_data));

    const uart_config_t cfg = {
        .baud_rate = GPS_BAUD_INIT,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_driver_install(GPS_UART, 4096, 0, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(GPS_UART, &cfg));
    ESP_ERROR_CHECK(uart_set_pin(GPS_UART, GPS_TX, GPS_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));

    xTaskCreate(gps_task, "gps", 4096, NULL, 10, NULL);
}

void gps_get(gps_data_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_data;
    xSemaphoreGive(s_lock);
}

double gps_distance_m(double lat1, double lon1, double lat2, double lon2)
{
    const double R = 6371000.0;
    const double d2r = M_PI / 180.0;
    double dlat = (lat2 - lat1) * d2r;
    double dlon = (lon2 - lon1) * d2r;
    double a = sin(dlat / 2) * sin(dlat / 2) +
               cos(lat1 * d2r) * cos(lat2 * d2r) * sin(dlon / 2) * sin(dlon / 2);
    return 2 * R * atan2(sqrt(a), sqrt(1 - a));
}

// hora UTC do GPS em segundos desde 1970 (0 se o GPS ainda não tem data)
int64_t gps_utc(const gps_data_t *g)
{
    if (g->year < 2020 || g->month < 1 || g->month > 12 || g->day < 1) return 0;
    int y = g->year, m = g->month, d = g->day;
    y -= m <= 2;
    int era = y / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int64_t dias = (int64_t)era * 146097 + (int64_t)doe - 719468;
    return dias * 86400 + g->hour * 3600 + g->min * 60 + g->sec;
}

double gps_rumo(double lat1, double lon1, double lat2, double lon2)
{
    double p1 = lat1 * M_PI / 180, p2 = lat2 * M_PI / 180, dl = (lon2 - lon1) * M_PI / 180;
    double y = sin(dl) * cos(p2);
    double x = cos(p1) * sin(p2) - sin(p1) * cos(p2) * cos(dl);
    double b = atan2(y, x) * 180 / M_PI;
    return b < 0 ? b + 360 : b;
}
