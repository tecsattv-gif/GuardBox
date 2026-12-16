#pragma once
// Teste: web rádio da ESP32-WROOM-32D direto para o rádio do caminhão (A2DP).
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

// situação da rádio = número de bipes ouvidos no caminhão quando não há música
typedef enum { SIT_OK = 0, SIT_SEM_WIFI = 1, SIT_SEM_RADIO = 2, SIT_ERRO_SOM = 3 } rsit_t;
extern volatile int g_sit;
extern volatile bool g_wifi;      // com IP
extern volatile bool g_tocando;   // o rádio do caminhão está a receber som

// bt.c
void bt_iniciar(void);
bool bt_escolher(int n);   // ligar ao aparelho n da procura
void bt_esquecer(void);
bool bt_ligado(void);
// radio.c
void radio_iniciar(void);
size_t radio_ler_pcm(uint8_t *d, size_t n);   // 44100 Hz, estéreo, 16 bits
void radio_estado(char *out, size_t n);
// config_web.c
void config_web_iniciar(void);
// serie.c
void serie_iniciar(bool config);
