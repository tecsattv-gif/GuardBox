// Teste da deteção de parado/a andar:  gcc -Wall -I main tools/teste_mov.c -lm -o /tmp/t && /tmp/t
#include <stdio.h>
#include "mov.h"
static mov_t m; static int64_t t; static double y; static bool parado; static int falhas;
static void ini(bool p) { m = (mov_t){0}; t = 100; y = 0; parado = p; }
// seg segundos a mostrar v no GPS, com real m/s de deslocamento e ruído de posição; devolve
// em que segundo o estado mudou (-1 = não mudou)
static int corre(int seg, float v, double real, int tacho)
{
    int mudou = -1;
    for (int i = 0; i < seg; i++, t++) {
        y += real;
        double r = 3 * sin(t * 0.7);
        mov_passo(&m, t, true, 46.4 + (y + r) / 111320.0, 0.2, v, tacho);
        bool a = parado;
        if (mov_andar(&m)) parado = false; else if (mov_parar(&m)) parado = true;
        if (a != parado && mudou < 0) mudou = i + 1;
    }
    return mudou;
}
static void ver(const char *n, bool ok, int s) { printf("%s  %s (%d s)\n", ok ? "ok   " : "FALHA", n, s); falhas += !ok; }
int main(void)
{
    int s;
    ini(false); s = corre(60, 6, 0, 0);   ver("parado, GPS a 6, tacografo em descanso: para", parado && s <= 10, s);
    ini(false); s = corre(60, 4, 0, -1);  ver("parado, GPS a 4, sem tacografo: para", parado && s <= 45, s);
    ini(false); s = corre(60, 6, 0, -1);  ver("parado, GPS a 6, sem tacografo: para", parado && s <= 45, s);
    ini(true);  s = corre(2700, 8, 0, 0); ver("45 min de pausa com GPS a 8: nao sai da pausa", parado, s);
    ini(true);  s = corre(2700, 8, 0, -1);ver("o mesmo sem tacografo", parado, s);
    ini(true);  corre(60, 0, 0, 0); s = corre(30, 8, 2.2, 3);   ver("arranca devagar, tacografo em conducao", !parado && s <= 5, s);
    ini(true);  corre(60, 0, 0, -1); s = corre(30, 8, 2.2, -1); ver("arranca devagar sem tacografo", !parado && s <= 15, s);
    ini(true);  corre(60, 0, 0, 0); s = corre(30, 40, 11, 0);   ver("a 40 com dado velho de descanso: conducao", !parado && s <= 4, s);
    ini(false); s = corre(300, 7, 1.9, -1); ver("fila a 7 km/h sem tacografo: continua conducao", !parado, s);
    ini(false); s = corre(30, 0, 0, 2);   ver("paragem normal: 10 s", parado && s == 10, s);
    return falhas;
}
