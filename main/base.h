#pragma once
// GuardBox - base de radares e parks da Europa incluída no próprio programa
// (main/base.bin, criada na compilação por tools/gerar_base.py).
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct { char id[4]; uint32_t data, ntiles, nrad, npark, nnomes; int16_t la0, la1, lo0, lo1; } base_cab_t;
typedef struct { int16_t la, lo; uint32_t r0, nr, p0, np; } base_tile_t;
typedef struct { int32_t lat, lon; int16_t td, rb; uint8_t mao_unica, tipo, limite, res; } base_rad_t;
typedef struct { int32_t lat, lon; int16_t rb; uint8_t mao_unica, flags; uint32_t nome; } base_park_t;
_Static_assert(sizeof(base_cab_t) == 32 && sizeof(base_tile_t) == 20 && sizeof(base_rad_t) == 16 &&
               sizeof(base_park_t) == 16, "formato da base.bin");

bool base_abrir(const uint8_t *b, size_t n);      // false: base vazia ou estragada
uint32_t base_data(void);                         // AAAAMMDD (0 = sem base)
bool base_cobre(int la, int lo);                  // o pedaço está na zona incluída?
const base_rad_t *base_radares(int la, int lo, int *n);
const base_park_t *base_parks(int la, int lo, int *n);
const char *base_nome(const base_park_t *p);
