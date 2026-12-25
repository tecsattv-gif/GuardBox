#pragma once
// GuardBox - configurações guardadas na memória (NVS)
#include <stdint.h>
#include <stdbool.h>

typedef struct {
    int limite_kmh;   // limite do camião (60..130), por omissão 90
    int brilho;       // brilho do ecrã em % (10..100), por omissão 100
    int contagem_s;   // segundos da contagem acima do limite (10..300), por omissão 60
    int aviso_modo;   // AVISO_VOZ / AVISO_BIPE / AVISO_MUDO
    int voz;          // 0 = feminina, 1 = masculina
    int volume;       // 0..100
    int comunidade;   // 1 = partilhar reportes e parks com o SpeedGuard (Firebase)
    int brilho_noite; // brilho do ecrã à noite em % (5..100), por omissão 30
    int noite_auto;   // 1 = brilho automático pelo sol (sem GPS: 20h–7h)
    int fuso;         // 0 = Portugal/Reino Unido (UTC+0), 1 = Europa Central (UTC+1), 2 = Europa de Leste (UTC+2), 3 = Brasil (UTC-3);
                      // só pelo automático: 4 = UTC+3 (Turquia, Bielorrússia, Moscovo), 5 = Islândia, 6 = Kaliningrado
    int fuso_auto;    // 1 = o fuso segue o país onde está, pelo GPS (só Europa)
} config_t;

enum { AVISO_VOZ = 0, AVISO_BIPE = 1, AVISO_MUDO = 2 };

// Escolher Brasil muda também as regras de condução e descanso (Lei 13.103/2015)
#define FUSO_BRASIL 3
#define FUSO_MAX 6
static inline bool fuso_brasil(int f) { return f == FUSO_BRASIL; }

extern config_t g_cfg;

// hora local a partir da hora UTC (segundos desde 1970), com o fuso e o horário de verão
int64_t config_hora_local(int64_t utc);

void config_carregar(void);   // lê da NVS (chamar depois de nvs_flash_init)
void config_guardar(void);    // grava na NVS
