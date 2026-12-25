#pragma once
// GuardBox - temperatura do ar no local (Open-Meteo, pela internet, com a posição do GPS).
#include <stdbool.h>

void clima_iniciar(void);
bool clima_temp(int *graus);   // false = ainda não há, ou a que há é antiga
