#pragma once
// Incluído em todos os ficheiros do LVGL (ver CMakeLists.txt da raiz): os objetos das telas ficam na PSRAM.
// Com o malloc normal, tudo o que tem menos de 4 KB vai para a memória interna, que é a do Wi-Fi: as telas da
// rádio com a lista gastavam ali várias dezenas de KB.
#include <stddef.h>
void *gb_lv_alloc(size_t n);
void *gb_lv_realloc(void *p, size_t n);
void gb_lv_free(void *p);
#define LV_MEM_CUSTOM_ALLOC gb_lv_alloc
#define LV_MEM_CUSTOM_REALLOC gb_lv_realloc
#define LV_MEM_CUSTOM_FREE gb_lv_free
