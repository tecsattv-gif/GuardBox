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

// ---- rádio (pasta radio/). Os avisos mandam: enquanto sai um, a música cala-se no alto-falante.
#include <stddef.h>
#include <stdint.h>
// 44100 Hz, estéreo, 16 bits. Demora o tempo que o som dura. NULL = só gasta o tempo.
void audio_musica(const int16_t *lr, size_t quadros);
void audio_musica_passo(void);   // de 100 em 100 ms: desliga o amplificador quando a música acaba
// Recebe uma cópia de cada aviso no momento em que começa a sair (para o Bluetooth). Tem de voltar logo.
typedef void (*audio_copia_t)(const int16_t *s, size_t quadros, int canais, int taxa);
void audio_copiar_avisos(audio_copia_t f);
