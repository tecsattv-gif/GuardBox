#pragma once
// GuardBox - TacoGuard: como o registo da jornada se guarda (NVS e partição "storage").
// Os eventos mantêm o formato de 8 bytes de sempre (as jornadas antigas continuam a
// abrir); as posições das paragens vão num bloco à parte, ligadas ao evento pela hora.
// Sem dependências da placa: testado no computador com tools/teste_tacopos.c.
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "taco.h"

#define MAX_EV 160
#define POS_NO_SETOR 2048          // onde começa o bloco dentro do setor da jornada
#define POS_MAGIC 0x31534F50u      // "POS1"

typedef struct { int32_t t; uint8_t tipo; uint8_t _r[3]; } ev_grav_t;
typedef struct { int32_t t, lat, lon; } pos_grav_t;
typedef struct {
    uint32_t magic, n;
    int64_t inicio;                // jornada a que pertence
    pos_grav_t p[MAX_EV];
} pos_bloco_t;

static inline void ev_para_grav(const taco_evento_t *ev, int n, ev_grav_t *g)
{
    for (int i = 0; i < n; i++) g[i] = (ev_grav_t){.t = ev[i].t, .tipo = ev[i].tipo};
}

static inline void ev_de_grav(const ev_grav_t *g, int n, taco_evento_t *ev)
{
    for (int i = 0; i < n; i++)
        ev[i] = (taco_evento_t){.t = g[i].t, .tipo = g[i].tipo, .lat = TEV_SEM_POS, .lon = TEV_SEM_POS};
}

// devolve o tamanho a gravar (0 = nenhuma posição)
static inline size_t pos_juntar(pos_bloco_t *b, int64_t inicio, const taco_evento_t *ev, int n)
{
    memset(b, 0, sizeof *b);
    b->magic = POS_MAGIC;
    b->inicio = inicio;
    for (int i = 0; i < n && b->n < MAX_EV; i++)
        if (ev[i].tipo < 10 && ev[i].lat != TEV_SEM_POS)
            b->p[b->n++] = (pos_grav_t){ev[i].t, ev[i].lat, ev[i].lon};
    return b->n ? offsetof(pos_bloco_t, p) + sizeof(pos_grav_t) * b->n : 0;
}

static inline void pos_repor(const pos_bloco_t *b, size_t tam, int64_t inicio, taco_evento_t *ev, int n)
{
    if (tam < offsetof(pos_bloco_t, p) || b->magic != POS_MAGIC || b->inicio != inicio) return;
    if (b->n > MAX_EV || tam < offsetof(pos_bloco_t, p) + sizeof(pos_grav_t) * b->n) return;
    for (uint32_t k = 0; k < b->n; k++)
        for (int i = 0; i < n; i++)
            if (ev[i].tipo < 10 && ev[i].t == b->p[k].t) {
                ev[i].lat = b->p[k].lat;
                ev[i].lon = b->p[k].lon;
                break;
            }
}
