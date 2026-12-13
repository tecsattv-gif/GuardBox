#pragma once
// GuardBox - pedidos HTTPS simples (GitHub e Firebase)
#include <stddef.h>

// Faz o pedido e devolve o código HTTP (ou -1). A resposta fica em *resp
// (alocada na PSRAM, terminada em 0; libertar com free) se resp != NULL.
int net_http(const char *metodo, const char *url, const char *corpo, char **resp, size_t *len, size_t max);
