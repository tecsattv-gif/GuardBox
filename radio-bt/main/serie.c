// Configuração pelo cabo USB (consola a 115200), sem precisar da página:
//   rede Nome do hotspot
//   senha a senha
//   ligar
// Lista do app WebRádio: codigo CODIGO-DO-APP, atualizar, lista, tocar N, proxima, anterior
#include "comum.h"
#include "util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "driver/uart.h"
#include "esp_system.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static bool s_radio;   // Bluetooth ligado
static cfg_t s_n;   // rascunho; só passa a valer com "ligar"

static void ajuda(void)
{
    printf("\n=== CONFIGURAR PELA CONSOLA ===\nEnvie uma linha de cada vez:\n  rede NOME-DO-HOTSPOT\n  senha SENHA-DO-HOTSPOT\n  ligar\n"
           "Lista do app WebRadio: codigo CODIGO-DO-APP | atualizar | lista | tocar N | proxima | anterior | avrcp\n"
           "Bluetooth: aparelho NOME (ex.: aparelho JBL; vazio = Pioneer) | bt NUMERO | esquecer\n"
           "(tambem: radio http://endereco | estado)\n");
}

static void linha(char *l)
{
    while (*l == ' ') l++;
    size_t n = strlen(l);
    char *v = strchr(l, ' ');
    if (v) *v++ = 0;
    else v = l + n;
    url_t u;
    if (!strcasecmp(l, "rede")) {
        if (!*v || strlen(v) > 32) { printf("ERRO: nome vazio ou grande demais\n"); return; }
        if (strcmp(v, s_n.ssid)) s_n.senha[0] = 0;
        strcpy(s_n.ssid, v);
        printf("OK: rede [%s]. Agora envie: senha ...\n", s_n.ssid);
    } else if (!strcasecmp(l, "senha")) {
        size_t k = strlen(v);
        if (k && (k < 8 || k > 63)) { printf("ERRO: a senha tem de ter 8 a 63 letras (recebi %u)\n", (unsigned)k); return; }
        strcpy(s_n.senha, v);
        printf("OK: senha com %u letras. Agora envie: ligar\n", (unsigned)k);
    } else if (!strcasecmp(l, "radio")) {
        if (strlen(v) >= sizeof s_n.url || !url_ler(v, &u)) { printf("ERRO: tem de comecar por http://\n"); return; }
        strcpy(s_n.url, v);
        printf("OK: radio [%s]\n", s_n.url);
    } else if (!strcasecmp(l, "ligar")) {
        if (!s_n.ssid[0]) { printf("ERRO: falta enviar primeiro: rede NOME\n"); return; }
        memcpy(s_n.bda, g_cfg.bda, 6);
        s_n.tem_bda = g_cfg.tem_bda;
        g_cfg = s_n;
        cfg_guardar();
        printf("GUARDADO. A reiniciar...\n");
        vTaskDelay(pdMS_TO_TICKS(500));
        esp_restart();
    } else if (!strcasecmp(l, "esquecer")) {
        if (s_radio) bt_esquecer();
        g_cfg.tem_bda = false;
        cfg_guardar();
        nvs_txt_gravar("bt_atual", "");
        printf("OK: radio do caminhao esquecido\n");
    } else if (!strcasecmp(l, "aparelho")) {   // aparelho NOME: esquece o atual e liga a este ao reiniciar
        bt_mudar_aparelho(v);
        printf(*v ? "OK: a reiniciar para procurar \"%s\" (ponha-o a emparelhar)\n" : "OK: a reiniciar para procurar o radio Pioneer%s\n", v);
        vTaskDelay(pdMS_TO_TICKS(500));
        esp_restart();
    } else if (!strcasecmp(l, "bt")) {
        printf(s_radio && bt_escolher(atoi(v)) ? "OK: a ligar ao aparelho %s\n" : "ERRO: use o numero que aparece em \"visto\" (%s)\n", v);
    } else if (!strcasecmp(l, "codigo")) {
        if (!lista_guardar_codigo(v)) { printf("ERRO: o codigo do app tem 16 letras e numeros, como aparece no app\n"); return; }
        printf(*v ? "OK: codigo guardado. Envie: atualizar\n" : "OK: codigo apagado\n");
    } else if (!strcasecmp(l, "atualizar")) {
        char c[24];
        lista_codigo(c, sizeof c);
        if (!c[0]) { printf("ERRO: falta o codigo: codigo CODIGO-DO-APP\n"); return; }
        nvs_handle_t h;
        if (nvs_open("radio", NVS_READWRITE, &h) == ESP_OK) { nvs_set_u8(h, "baixar", 1); nvs_commit(h); nvs_close(h); }
        printf("OK: a reiniciar para baixar a lista do app...\n");
        vTaskDelay(pdMS_TO_TICKS(500));
        esp_restart();
    } else if (!strcasecmp(l, "lista")) {
        int n = lista_total();
        char c[24];
        lista_codigo(c, sizeof c);
        printf("codigo [%s], %d radios guardadas:\n", c, n);
        for (int i = 0; i < n; i++) {
            char nome[LISTA_NOME], url[LISTA_URL];
            if (lista_ler(i, nome, sizeof nome, url, sizeof url)) printf("%2d  %s  (%s)\n", i + 1, nome, url);
        }
    } else if (!strcasecmp(l, "tocar")) {
        int k = atoi(v);
        if (!s_radio || k < 1 || k > lista_total()) { printf("ERRO: use o numero que aparece em \"lista\"\n"); return; }
        radio_ir(k);
        printf("OK: a mudar para a radio %d\n", k);
    } else if (!strcasecmp(l, "proxima") || !strcasecmp(l, "anterior")) {
        if (s_radio) radio_mudar(strcasecmp(l, "proxima") ? -1 : 1);
        printf("OK\n");
    } else if (!strcasecmp(l, "avrcp")) {
        printf("pedidos do radio do caminhao: [%s]\n", s_radio ? bt_pedidos() : "");
    } else if (!strcasecmp(l, "estado")) {
        printf("rede [%s], senha com %u letras, radio [%s]\n", s_n.ssid, (unsigned)strlen(s_n.senha), s_n.url);
    } else ajuda();
}

static void tarefa(void *x)
{
    static char b[220];
    size_t n = 0;
    int parado = 0;
    while (true) {
        uint8_t c;
        if (uart_read_bytes(UART_NUM_0, &c, 1, pdMS_TO_TICKS(100)) == 1) {
            parado = 0;
            if (c == '\r' || c == '\n') {
                if (n) { b[n] = 0; n = 0; linha(b); }
            } else if (c == 8 || c == 127) { if (n) n--; }
            else if (c >= 32 && n < sizeof b - 1) b[n++] = c;
        } else if (n && ++parado > 20) {   // consolas que não mandam o fim da linha: 2 s sem nada
            b[n] = 0; n = 0; parado = 0;
            linha(b);
        }
    }
}

void serie_iniciar(bool config)
{
    s_n = g_cfg;
    s_radio = !config;
    if (uart_driver_install(UART_NUM_0, 512, 0, 0, NULL, 0) != ESP_OK) return;
    xTaskCreate(tarefa, "serie", 3072, NULL, 3, NULL);
    if (config) ajuda();
}
