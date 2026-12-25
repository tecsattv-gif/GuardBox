#pragma once
// GuardBox - fuso horário pela posição do GPS
#include <stdbool.h>
#include <stdint.h>

// fuso (índice de config_hora_local) do país onde está a posição; -1 = no mar ou fora do mapa
int fuso_da_posicao(double lat, double lon);

// Modo automático: chamar com cada posição boa. Devolve o fuso novo quando é para mudar, senão -1.
// A 1.ª posição depois de ligar vale logo; a seguir, 2 minutos seguidos no país novo.
int fuso_auto_passo(int atual, double lat, double lon, int64_t agora_s);
void fuso_auto_reiniciar(void);   // a próxima posição vale logo
