#include <stdio.h>
#include "../main/fuso.h"
#include "../main/config.h"
typedef struct { const char *n; double la, lo; int f; } caso_t;
static const caso_t C[] = {
    {"Lisboa",38.72,-9.14,0},{"Porto",41.15,-8.61,0},{"Leomil A25",40.59,-6.95,0},{"Vilar Formoso",40.61,-6.86,0},{"Fuentes de Onoro",40.585,-6.79,1},
    {"Elvas",38.88,-7.16,0},{"Badajoz",38.88,-6.97,1},{"Valenca",42.02,-8.645,0},{"Tui",42.055,-8.64,1},{"Madrid",40.42,-3.70,1},
    {"Funchal",32.66,-16.93,0},{"Las Palmas",28.1,-15.45,0},{"Londres",51.5,-0.12,0},{"Dover",51.135,1.3,0},{"Calais",50.95,1.86,1},{"Dublin",53.33,-6.3,0},
    {"Belfast",54.58,-5.95,0},{"Paris",48.85,2.35,1},{"Bruxelas",50.85,4.35,1},{"Berlim",52.5,13.4,1},{"Oslo",59.92,10.75,1},{"Estocolmo",59.33,18.0,1},
    {"Haparanda",65.835,24.10,1},{"Tornio",65.86,24.20,2},{"Helsinquia",60.2,24.93,2},{"Suwalki",54.1,22.93,1},{"Kaunas",54.9,23.9,2},{"Kaliningrado",54.71,20.5,6},
    {"Medyka",49.80,22.90,1},{"Lviv",49.84,24.03,2},{"Budapeste",47.5,19.05,1},{"Nadlac",46.16,20.78,2},{"Belgrado",44.8,20.47,1},{"Sofia",42.7,23.32,2},
    {"Atenas",37.98,23.73,2},{"Skopje",42.0,21.43,1},{"Roma",41.9,12.5,1},{"Istambul",41.05,28.9,4},{"Edirne",41.67,26.56,4},{"Minsk",53.9,27.56,4},{"Moscovo",55.75,37.6,4},
    {"Chisinau",47.01,28.86,2},{"Reiquiavique",64.13,-21.85,5},{"Canal da Mancha",50.2,-1.0,-1},{"Atlantico",45,-15,-1},{"Brasilia",-15.8,-47.9,-1},{"Marrocos",33.5,-7.6,-1},
};
static int64_t hl(int f, int64_t u) { g_cfg.fuso = f; return (config_hora_local(u) - u) / 3600; }
#define OK(c) do { if (!(c)) { printf("FALHOU linha %d: %s\n", __LINE__, #c); return 1; } } while (0)
int main(void)
{
    int m = 0;
    for (unsigned i = 0; i < sizeof C / sizeof C[0]; i++) {
        int f = fuso_da_posicao(C[i].la, C[i].lo);
        if (f != C[i].f) { printf("FALHOU %s: %d, esperava %d\n", C[i].n, f, C[i].f); m = 1; }
    }
    if (m) return 1;
    // verão: 28/03/2027 e 31/10/2027 às 01:00 UTC
    int64_t mar = 1806195600, out = 1824944400;
    for (int f = 0; f < 3; f++) { OK(hl(f, mar - 1) == f); OK(hl(f, mar) == f + 1); OK(hl(f, out - 1) == f + 1); OK(hl(f, out) == f); }
    OK(hl(3, mar) == -3 && hl(4, mar) == 3 && hl(5, mar) == 0 && hl(6, mar) == 2);
    // ao ligar vale logo; depois são 2 minutos seguidos; no mar não muda
    fuso_auto_reiniciar();
    OK(fuso_auto_passo(1, 40.59, -6.95, 0) == 0);
    int64_t t = 10; int r = -1;
    for (; t < 125; t += 5) OK(fuso_auto_passo(0, 40.585, -6.79, t) == -1);
    OK(fuso_auto_passo(0, 40.59, -6.95, t) == -1);          // voltou atrás: recomeça
    int64_t t0 = t += 5;
    while (r < 0 && t < t0 + 300) { r = fuso_auto_passo(0, 40.585, -6.79, t); t += 5; }
    OK(r == 1 && t - 5 - t0 == 120);
    OK(fuso_auto_passo(1, 50.2, -1.0, t) == -1);
    puts("tudo certo");
    return 0;
}
