#pragma once
// GuardBox - porque é que a placa reiniciou. Guarda na NVS os últimos reinícios que não
// foram pedidos (a corrente ligada e a atualização não contam) e mostra-os nas Configurações.
#include <stddef.h>
#include <stdint.h>

void diag_iniciar(void);              // logo depois da NVS
void diag_marcar_atualizacao(void);   // antes do reinício da atualização
void diag_passo(int64_t utc);         // de 5 em 5 s, depois do arranque; utc = 0 se ainda não há hora
int  diag_texto(char *b, size_t n);   // devolve quantos reinícios há registados
