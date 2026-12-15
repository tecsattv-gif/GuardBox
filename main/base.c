// GuardBox - leitura da base incluída no programa (ver base.h)
#include "base.h"

#include <string.h>

static const base_cab_t *s_c;
static const base_tile_t *s_t;
static const base_rad_t *s_r;
static const base_park_t *s_p;
static const char *s_n;

bool base_abrir(const uint8_t *b, size_t n)
{
    s_c = NULL;
    if (!b || ((uintptr_t)b & 3) || n < sizeof(base_cab_t)) return false;
    const base_cab_t *c = (const base_cab_t *)b;
    if (memcmp(c->id, "GBB1", 4)) return false;
    uint64_t t = sizeof *c + (uint64_t)c->ntiles * sizeof(base_tile_t) + (uint64_t)c->nrad * sizeof(base_rad_t) +
                 (uint64_t)c->npark * sizeof(base_park_t) + c->nnomes;
    if (n < t || c->nnomes == 0) return false;
    s_t = (const base_tile_t *)(c + 1);
    s_r = (const base_rad_t *)(s_t + c->ntiles);
    s_p = (const base_park_t *)(s_r + c->nrad);
    s_n = (const char *)(s_p + c->npark);
    if (s_n[c->nnomes - 1]) return false;
    s_c = c;
    return true;
}

uint32_t base_data(void) { return s_c ? s_c->data : 0; }

bool base_cobre(int la, int lo)
{
    return s_c && la >= s_c->la0 && la < s_c->la1 && lo >= s_c->lo0 && lo < s_c->lo1;
}

static const base_tile_t *pedaco(int la, int lo)
{
    for (uint32_t i = 0; s_c && i < s_c->ntiles; i++)
        if (s_t[i].la == la && s_t[i].lo == lo) return &s_t[i];
    return NULL;
}

const base_rad_t *base_radares(int la, int lo, int *n)
{
    const base_tile_t *t = pedaco(la, lo);
    *n = t && (uint64_t)t->r0 + t->nr <= s_c->nrad ? (int)t->nr : 0;
    return *n ? s_r + t->r0 : NULL;
}

const base_park_t *base_parks(int la, int lo, int *n)
{
    const base_tile_t *t = pedaco(la, lo);
    *n = t && (uint64_t)t->p0 + t->np <= s_c->npark ? (int)t->np : 0;
    return *n ? s_p + t->p0 : NULL;
}

const char *base_nome(const base_park_t *p) { return p->nome < s_c->nnomes ? s_n + p->nome : ""; }
