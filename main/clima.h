#pragma once
// GuardBox - temperatura do ar no local (Open-Meteo, pela internet, com a posição do GPS).
#include <stdbool.h>
#include <stddef.h>

void clima_passo(void);        // de 5 em 5 s, numa tarefa com pilha grande
bool clima_temp(int *graus);   // false = ainda não há, ou a que há é antiga
void clima_texto(char *b, size_t n);   // a temperatura, ou porque não há
