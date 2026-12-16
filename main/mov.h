#pragma once
// GuardBox - decide se o camião está parado ou a andar.
// A velocidade do GPS sozinha não chega: parado entre camiões ou edifícios ela pode
// "andar" a 5-10 km/h. Por isso conta também o que diz o tacógrafo e se a posição mudou.
// Sem dependências do ESP-IDF, para se poder testar no computador (tools/teste_mov.c).
#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#define MOV_KMH_CERTO  15.0f   // a partir daqui está mesmo a andar, diga o tacógrafo o que disser
#define MOV_METROS     15.0    // deslocamento que prova movimento
#define MOV_JANELA_S   30      // sem esse deslocamento durante este tempo: imóvel

typedef struct {
    bool    tem_ancora, imovel;
    double  lat, lon;          // posição de referência
    int64_t t_ancora, t_moveu; // segundos (relógio interno)
    int     andando_s, parado_s;
} mov_t;

static inline double mov_dist(double la1, double lo1, double la2, double lo2)
{
    double dy = (la2 - la1) * 111320.0;
    double dx = (lo2 - lo1) * 111320.0 * cos(la1 * 0.017453292519943295);
    return sqrt(dx * dx + dy * dy);
}

// Chamar uma vez por segundo. gps_ok = posição recente; tacho = atividade do tacógrafo
// (0 descanso, 1 disponível, 2 trabalho, 3 condução, -1 sem dados recentes).
static inline void mov_passo(mov_t *m, int64_t t, bool gps_ok, double lat, double lon, float v, int tacho)
{
    if (!gps_ok) {
        m->tem_ancora = m->imovel = false;
        v = 0;
    } else if (!m->tem_ancora) {
        m->tem_ancora = true;
        m->imovel = false;
        m->lat = lat; m->lon = lon;
        m->t_ancora = t;
        m->t_moveu = t - 1000;
    } else if (mov_dist(m->lat, m->lon, lat, lon) >= MOV_METROS) {
        m->imovel = false;
        m->lat = lat; m->lon = lon;
        m->t_ancora = m->t_moveu = t;
    } else if (t - m->t_ancora >= MOV_JANELA_S) {
        m->imovel = true;
        m->lat = lat; m->lon = lon;
        m->t_ancora = t;
    }
    bool moveu = t - m->t_moveu <= 10;
    bool tacho_parado = tacho >= 0 && tacho <= 2;

    if (v < 3 || (v < MOV_KMH_CERTO && (tacho_parado || (m->imovel && tacho != 3)))) {
        m->parado_s++;
        m->andando_s = 0;
    } else if (v >= MOV_KMH_CERTO || (v >= 6 && (moveu || tacho == 3))) {
        m->andando_s++;
        m->parado_s = 0;
    }
}

static inline bool mov_andar(const mov_t *m) { return m->andando_s >= 3; }
static inline bool mov_parar(const mov_t *m) { return m->parado_s >= 10; }
