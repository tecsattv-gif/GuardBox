// Teste do registo das posições:  gcc -Wall -Wextra -I main tools/teste_tacopos.c -o /tmp/t && /tmp/t
#include <assert.h>
#include <stdio.h>
#include "tacopos.h"
int main(void)
{
    assert(sizeof(ev_grav_t) == 8);                                   // formato antigo
    assert(16 + sizeof(ev_grav_t) * MAX_EV <= POS_NO_SETOR);
    assert(POS_NO_SETOR + sizeof(pos_bloco_t) <= 4096 && sizeof(pos_bloco_t) % 16 == 0);
    static taco_evento_t a[MAX_EV], b[MAX_EV];
    static ev_grav_t g[MAX_EV];
    static pos_bloco_t p;
    for (int i = 0; i < MAX_EV; i++)
        a[i] = (taco_evento_t){.t = i * 60, .tipo = i % 2 ? TACO_PAUSA : TACO_CONDUCAO,
                               .lat = i % 2 ? 46580120 + i : TEV_SEM_POS, .lon = i % 2 ? -340210 - i : TEV_SEM_POS};
    a[4].tipo = TEV_INFR_VEL; a[4].t = a[5].t;                        // infração à mesma hora da pausa
    ev_para_grav(a, MAX_EV, g);
    size_t n = pos_juntar(&p, 1000, a, MAX_EV);
    ev_de_grav(g, MAX_EV, b);
    pos_repor(&p, n, 1000, b, MAX_EV);
    for (int i = 0; i < MAX_EV; i++)
        assert(a[i].t == b[i].t && a[i].tipo == b[i].tipo && a[i].lat == b[i].lat && a[i].lon == b[i].lon);
    ev_de_grav(g, MAX_EV, b);
    pos_repor(&p, n, 2000, b, MAX_EV);                                // de outra jornada: não usa
    assert(b[1].lat == TEV_SEM_POS);
    memset(&p, 0xFF, sizeof p);                                       // jornada antiga: flash apagada
    pos_repor(&p, sizeof p, 1000, b, MAX_EV);
    assert(b[1].lat == TEV_SEM_POS);
    assert(pos_juntar(&p, 1000, b, MAX_EV) == 0);
    puts("tudo certo");
    return 0;
}
