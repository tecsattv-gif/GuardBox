#pragma once
// GuardBox - SpeedGuard: radares, avisos da comunidade e parks
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    RT_FIXO = 0, RT_MOVEL, RT_MEDIA, RT_SEMAFORO,
    RT_POLICIA, RT_ACIDENTE, RT_FILA, RT_OBRA, RT_PERIGO,
    RT_N
} radar_tipo_t;

#define RT_E_AVISO(t) ((t) >= RT_POLICIA)

extern const char *const radar_tipo_txt[RT_N];

typedef struct {
    bool ativo;
    radar_tipo_t tipo;
    int dist;          // metros
    int limite;        // km/h (0 = desconhecido)
    bool comunidade;   // reportado por motoristas
} radar_alerta_t;

// flags dos parks
enum { PK_WC = 1, PK_DUCHE = 2, PK_COMBUST = 4, PK_RESTAUR = 8, PK_SEGURO = 16, PK_MEU = 32, PK_COMUNID = 64 };

typedef struct {
    char nome[40];
    float dist_km;
    uint8_t flags;
    double lat, lon;
} park_frente_t;

typedef struct {
    int radares, avisos, parks, tiles;
    bool sd;
    int pendentes;   // reportes à espera de Wi-Fi
    int net;         // última resposta da internet (código HTTP, -1 = sem resposta, 0 = nada ainda)
    char origem[48];
} radar_base_t;

void radar_iniciar(void);                       // depois do SD, GPS e Wi-Fi
void radar_alerta(radar_alerta_t *out);
int  radar_parks(park_frente_t *out, int max);  // parks à frente, no sentido em que vai
bool radar_parks_a_frente(void);                // true: a andar (só os da frente); false: parado (os mais próximos)
void radar_base(radar_base_t *out);

// reportar no sítio onde está agora (posição e rumo do GPS)
bool radar_reportar(radar_tipo_t tipo, int limite);
// park: tipo 0 = Park, 1 = Posto, 2 = Área; flags PK_*
bool radar_adicionar_park(const char *nome, int tipo, uint8_t flags);

// radar móvel com mais de 48 h: "Ainda está lá?"
bool radar_pergunta_ativa(void);
void radar_responder(bool ainda_la);
