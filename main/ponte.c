// GuardBox - ligação à ESP32 da ponte Bluetooth do tacógrafo VDO DTCO.
// A ponte (pasta ponte/ do repositório) fala com o tacógrafo pelo Bluetooth
// clássico e manda linhas de texto "$GB,..." por esta UART.
// Os dados recebidos do tacógrafo ficam também gravados no cartão SD
// (gb/dtco_dados.txt) para se poder estudar o formato.

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sdkconfig.h"
#include "ponte.h"
#include "sdcard.h"

#define TAG          "ponte"
#define PONTE_UART   CONFIG_GUARDBOX_PONTE_UART_NUM
#define PONTE_TX     CONFIG_GUARDBOX_PONTE_TX_PIN
#define PONTE_RX     CONFIG_GUARDBOX_PONTE_RX_PIN
#define PONTE_BAUD   115200

static ponte_info_t s_info;
static int64_t s_ult_contacto = 0;
static SemaphoreHandle_t s_mx;
static bool s_iniciada = false;

static void enviar(const char *l)
{
    if (!s_iniciada) return;
    uart_write_bytes(PONTE_UART, l, strlen(l));
    uart_write_bytes(PONTE_UART, "\n", 1);
}

static void gravar_sd(const char *hex)
{
    if (!sdcard_montado()) return;
    static bool pasta = false;
    if (!pasta) pasta = sdcard_criar_pasta(SDCARD_RAIZ "/gb");
    FILE *f = fopen(SDCARD_RAIZ "/gb/dtco_dados.txt", "a");
    if (!f) return;
    fprintf(f, "%lld %s\n", (long long)(esp_timer_get_time() / 1000), hex);
    fclose(f);
}

static void tratar(char *l)
{
    if (strncmp(l, "$GB,", 4) != 0) return;
    char *c = l + 4;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    s_ult_contacto = esp_timer_get_time();
    if (!strncmp(c, "VER,", 4)) {
        snprintf(s_info.versao, sizeof s_info.versao, "%s", c + 4);
    } else if (!strncmp(c, "EST,", 4)) {
        char *est = c + 4;
        char *det = strchr(est, ',');
        if (det) *det++ = 0;
        snprintf(s_info.estado, sizeof s_info.estado, "%s", est);
        snprintf(s_info.detalhe, sizeof s_info.detalhe, "%s", det ? det : "");
        if (strcmp(est, "PIN") != 0) s_info.pede_pin = false;
        if (!strcmp(est, "PROCURA")) s_info.vistos[0] = 0;
    } else if (!strncmp(c, "PIN?", 4)) {
        s_info.pede_pin = true;
    } else if (!strncmp(c, "NUM,", 4)) {
        snprintf(s_info.numero, sizeof s_info.numero, "%s", c + 4);
    } else if (!strncmp(c, "VIS,", 4)) {
        char *nome = strchr(c + 4, ',');
        nome = nome ? nome + 1 : c + 4;
        size_t u = strlen(s_info.vistos);
        if (u + strlen(nome) + 4 < sizeof s_info.vistos)
            snprintf(s_info.vistos + u, sizeof s_info.vistos - u, "%s%s", u ? ", " : "", nome);
        ESP_LOGI(TAG, "visto: %s", c + 4);
    } else if (!strncmp(c, "DAD,", 4)) {
        const char *hex = c + 4;
        s_info.bytes += strlen(hex) / 2;
        s_info.ult_dado_us = esp_timer_get_time();
        snprintf(s_info.ult_hex, sizeof s_info.ult_hex, "%s", hex);
        xSemaphoreGive(s_mx);
        ESP_LOGI(TAG, "DTCO: %s", hex);
        gravar_sd(hex);
        return;
    }
    xSemaphoreGive(s_mx);
}

static void tarefa(void *arg)
{
    (void)arg;
    static char linha[300];
    int pos = 0;
    uint8_t buf[128];
    while (true) {
        int n = uart_read_bytes(PONTE_UART, buf, sizeof buf, pdMS_TO_TICKS(100));
        for (int i = 0; i < n; i++) {
            char ch = (char)buf[i];
            if (ch == '\r') continue;
            if (ch == '\n') {
                linha[pos] = 0;
                if (pos) tratar(linha);
                pos = 0;
            } else if (pos < (int)sizeof linha - 1) {
                linha[pos++] = ch;
            } else {
                pos = 0;
            }
        }
    }
}

void ponte_iniciar(void)
{
    s_mx = xSemaphoreCreateMutex();
    snprintf(s_info.estado, sizeof s_info.estado, "-");
    const uart_config_t cfg = {
        .baud_rate = PONTE_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    if (uart_driver_install(PONTE_UART, 4096, 1024, 0, NULL, 0) != ESP_OK) {
        ESP_LOGE(TAG, "UART da ponte não iniciou");
        return;
    }
    uart_param_config(PONTE_UART, &cfg);
    uart_set_pin(PONTE_UART, PONTE_TX, PONTE_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    // sem ponte ligada o pino RX fica no ar: puxa para cima para não ler lixo
    gpio_pullup_en(PONTE_RX);
    s_iniciada = true;
    xTaskCreate(tarefa, "ponte", 4096, NULL, 6, NULL);
    ESP_LOGI(TAG, "à escuta da ponte (TX GPIO%d, RX GPIO%d)", PONTE_TX, PONTE_RX);
}

void ponte_info(ponte_info_t *out)
{
    if (!s_mx) { memset(out, 0, sizeof *out); return; }
    xSemaphoreTake(s_mx, portMAX_DELAY);
    *out = s_info;
    out->presente = s_ult_contacto && (esp_timer_get_time() - s_ult_contacto) < 6000000;
    xSemaphoreGive(s_mx);
}

void ponte_enviar_pin(const char *digitos)
{
    char l[40];
    snprintf(l, sizeof l, "$GB,PIN,%s", digitos);
    enviar(l);
    if (s_mx) {
        xSemaphoreTake(s_mx, portMAX_DELAY);
        s_info.pede_pin = false;
        xSemaphoreGive(s_mx);
    }
}

void ponte_esquecer(void) { enviar("$GB,ESQ"); }
void ponte_procurar(void) { enviar("$GB,PROC"); }
