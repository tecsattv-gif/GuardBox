#pragma once
// GuardBox - cartão microSD (SDMMC 4 bits, alimentação pelo LDO interno 4)
#include <stdbool.h>
#include <stdint.h>

#define SDCARD_RAIZ "/sdcard"

bool sdcard_montar(void);      // chamar antes do Wi-Fi
bool sdcard_montado(void);
uint32_t sdcard_mb(void);      // tamanho do cartão em MB (0 = sem cartão)
bool sdcard_criar_pasta(const char *caminho);   // cria as pastas do caminho (como mkdir -p)
