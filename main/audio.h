#pragma once
// GuardBox - som: codec ES8311 + amplificador NS4150 (alto-falante da placa)
#include <stdbool.h>

// Liga o codec, o I2S e o amplificador. Chamar depois do toque (usa o mesmo I2C).
void audio_iniciar(void);

// Bipe (o mesmo do TacoGuard e do SpeedGuard). Respeita Voz/Bipe/Mudo e o volume.
void audio_bip(void);

// Fala uma frase feita de pedaços gravados no cartão SD (ex.: "radar_fixo",
// "a_1000_metros", "limite_90"). Sem cartão/arquivos ou no modo Bipe: toca o bipe.
// No modo Mudo não toca nada.
void audio_falar(const char *const *pedacos, int n);
void audio_falar1(const char *pedaco);

// true se encontrou a pasta de vozes no cartão SD
bool audio_tem_vozes(void);
const char *audio_pasta_vozes(void);
