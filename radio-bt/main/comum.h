#pragma once
// Web rádio da ESP32-WROOM-32D direto para o rádio do caminhão (A2DP).
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define URL_PADRAO "http://centova5.transmissaodigital.com:8110/"   // Studio Souto Sertanejo Raiz
#define NOME_BT    "GuardBox Radio"
#define AP_NOME    "GuardBox-Radio"
#define AP_SENHA   "guardbox1"

typedef struct {
    char ssid[33], senha[65], url[160];
    uint8_t bda[6];
    bool tem_bda;
} cfg_t;
extern cfg_t g_cfg;
void cfg_guardar(void);
// textos à parte na memória (não mudam o tamanho de cfg_t, que apagaria o Wi-Fi guardado)
void nvs_txt_ler(const char *chave, char *out, size_t max);
void nvs_txt_gravar(const char *chave, const char *txt);
// Bluetooth: "bt_nome" = parte do nome do aparelho a procurar ("" = rádio Pioneer do caminhão),
// "bt_atual" = nome do aparelho ligado, "bt_vistos" = nomes vistos na última procura (um por linha)
void bt_mudar_aparelho(const char *nome);   // esquece o atual e passa a procurar este

// situação da rádio = número de bipes ouvidos no caminhão quando não há música
typedef enum { SIT_OK = 0, SIT_SEM_WIFI = 1, SIT_SEM_RADIO = 2, SIT_ERRO_SOM = 3 } rsit_t;
extern volatile int g_sit;
extern volatile bool g_wifi;      // com IP
extern volatile bool g_tocando;   // o rádio do caminhão está a receber som

// bt.c
void bt_iniciar(void);
// procura pedida na página de configuração (só no modo de configuração, sem A2DP)
bool bt_procura_iniciar(void);
void bt_procura_json(char *out, size_t max);   // {"a":a procurar,"v":[nomes]}
bool bt_escolher(int n);   // ligar ao aparelho n da procura
void bt_esquecer(void);
bool bt_ligado(void);
void bt_titulos(const char *radio, const char *musica);   // visor do rádio do caminhão
const char *bt_pedidos(void);   // pedidos AVRCP do rádio do caminhão desde que ligou
// lista.c: lista de rádios do app WebRádio (Firebase)
#define LISTA_MAX  40
#define LISTA_NOME 48
#define LISTA_URL  200
int  lista_baixar(void);                 // número de rádios guardadas, ou -1 se não deu
int  lista_total(void);
bool lista_ler(int i, char *nome, size_t nmax, char *url, size_t umax);
void lista_codigo(char *out, size_t max);
bool lista_guardar_codigo(const char *c); // "" apaga
// radio.c
void radio_iniciar(void);
void radio_mudar(int passo);             // +1 próxima, -1 anterior (botões do rádio do caminhão)
void radio_ir(int n);                    // rádio n da lista (1, 2, ...)
size_t radio_ler_pcm(uint8_t *d, size_t n);   // 44100 Hz, estéreo, 16 bits
void radio_estado(char *out, size_t n);
// config_web.c
void config_web_iniciar(void);
// serie.c
void serie_iniciar(bool config);
