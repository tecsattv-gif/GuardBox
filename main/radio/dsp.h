#pragma once
// Equalizador de 5 bandas, limitador e barras do som. Sem ESP-IDF, para se poder testar no PC.
#include <stddef.h>
#include <stdint.h>
#define EQ_N 5       // 100 Hz, 300 Hz, 1 kHz, 3 kHz, 10 kHz
#define BARRAS 16
void dsp_eq(int banda, int db);              // -10 a +10 dB
void dsp_som(const int16_t *lr, float *e, float *d, size_t fr);   // equaliza e limita os dois canais (saída -32767..32767)
void dsp_forte(float *x, size_t n, float sobe);   // mono, para o alto-falante
void dsp_barras(uint8_t o[BARRAS]);          // 0 a 100
