#pragma once
// GuardBox - configurações guardadas na memória (NVS)
#include <stdint.h>

typedef struct {
    int limite_kmh;   // limite do camião (60..130), por omissão 90
    int brilho;       // brilho do ecrã em % (10..100), por omissão 100
    int contagem_s;   // segundos da contagem acima do limite (10..300), por omissão 60
    int fuso;         // 0 = Portugal/Reino Unido (UTC+0), 1 = Europa Central (UTC+1), 2 = Europa de Leste (UTC+2), 3 = Brasil (UTC-3)
} config_t;

extern config_t g_cfg;

void config_carregar(void);   // lê da NVS (chamar depois de nvs_flash_init)
void config_guardar(void);    // grava na NVS
