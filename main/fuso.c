// GuardBox - fuso horário pela posição do GPS (contornos em fusos_dados.h)
#include "fuso.h"

#include "fusos_dados.h"

#define ESPERA_S 120

int fuso_da_posicao(double lat, double lon)
{
    if (lon > 45.0) return -1;   // Rússia a leste daqui tem outros fusos
    double x = (lon - FUSOS_LON0) / FUSOS_PX, y = (lat - FUSOS_LAT0) / FUSOS_PY;
    if (x < 0 || y < 0 || x > 65535 || y > 65535) return -1;
    // par-ímpar por fuso: um buraco (país de outro fuso lá dentro) anula o contorno de fora
    uint32_t dentro = 0;
    for (unsigned a = 0; a < sizeof FUSOS_ANEIS / sizeof FUSOS_ANEIS[0]; a++) {
        const fuso_anel_t *r = &FUSOS_ANEIS[a];
        if (x < r->x0 || x > r->x1 || y < r->y0 || y > r->y1) continue;
        const uint16_t (*p)[2] = &FUSOS_PTS[r->ini];
        bool d = false;
        for (uint32_t i = 0, j = r->n - 1; i < r->n; j = i++) {
            double yi = p[i][1], yj = p[j][1];
            if ((yi > y) != (yj > y) && x < ((double)p[j][0] - p[i][0]) * (y - yi) / (yj - yi) + p[i][0]) d = !d;
        }
        if (d) dentro ^= 1u << r->fuso;
    }
    for (int f = 0; f < 8; f++) if (dentro & (1u << f)) return f;
    return -1;
}

static bool s_primeira = true;
static int s_cand = -1;
static int64_t s_desde;

void fuso_auto_reiniciar(void) { s_primeira = true; s_cand = -1; }

int fuso_auto_passo(int atual, double lat, double lon, int64_t agora_s)
{
    int f = fuso_da_posicao(lat, lon);
    if (f < 0) return -1;                 // no mar: fica com a hora que tinha
    bool ja = s_primeira;
    s_primeira = false;
    if (f == atual) { s_cand = -1; return -1; }
    if (ja) return f;
    if (f != s_cand) { s_cand = f; s_desde = agora_s; return -1; }
    if (agora_s - s_desde < ESPERA_S) return -1;
    s_cand = -1;
    return f;
}
