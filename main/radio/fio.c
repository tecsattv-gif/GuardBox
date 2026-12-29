#include "fio.h"
#include <string.h>

static uint16_t s_tab[256];
static void tabela(void)
{
    if (s_tab[1]) return;
    for (int i = 0; i < 256; i++) {
        uint16_t c = i << 8;
        for (int k = 0; k < 8; k++) c = c & 0x8000 ? c << 1 ^ 0x1021 : c << 1;
        s_tab[i] = c;
    }
}
static inline uint16_t crc1(uint16_t c, uint8_t b) { return c << 8 ^ s_tab[(c >> 8 ^ b) & 255]; }

size_t fio_montar(uint8_t *o, uint8_t tipo, const void *a, size_t na, const void *b, size_t nb)
{
    tabela();
    size_t t = na + nb;
    o[0] = 0xA5; o[1] = 0x5A; o[2] = tipo; o[3] = t; o[4] = t >> 8;
    memcpy(o + 5, a, na);
    if (nb) memcpy(o + 5 + na, b, nb);
    uint16_t c = 0xFFFF;
    for (size_t i = 2; i < t + 5; i++) c = crc1(c, o[i]);
    o[t + 5] = c; o[t + 6] = c >> 8;
    return t + 7;
}

bool fio_byte(fio_t *f, uint8_t c)
{
    switch (f->fase) {
    case 0: if (c == 0xA5) f->fase = 1; return false;
    case 1:
        f->fase = c == 0x5A ? 2 : c == 0xA5 ? 1 : 0;
        f->n = 0; f->crc = 0xFFFF;
        tabela();
        return false;
    case 2:
        f->cab[f->n++] = c;
        f->crc = crc1(f->crc, c);
        if (f->n < 3) return false;
        f->tipo = f->cab[0];
        f->tam = f->cab[1] | f->cab[2] << 8;
        f->n = 0;
        if (f->tam > FIO_MAX) { f->fase = 0; f->erros++; return false; }
        f->fase = f->tam ? 3 : 4;
        return false;
    case 3:
        f->d[f->n++] = c;
        f->crc = crc1(f->crc, c);
        if (f->n == f->tam) { f->fase = 4; }
        return false;
    case 4: f->cab[0] = c; f->fase = 5; return false;
    default:
        f->fase = 0;
        if ((f->cab[0] | c << 8) != f->crc) { f->erros++; return false; }
        return true;
    }
}
