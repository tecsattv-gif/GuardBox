#!/bin/sh
# Fuso horário pela posição e horário de verão, no computador.
set -e
cd "$(dirname "$0")/.."
d=$(mktemp -d)
echo '#define ESP_LOGI(t, ...) ((void)(t))
#define ESP_LOGE(t, ...) ((void)(t))' > "$d/esp_log.h"
cat > "$d/nvs.h" <<'H'
#include <stdint.h>
typedef int nvs_handle_t;
enum { ESP_OK = 0, NVS_READONLY, NVS_READWRITE };
static int nvs_open(const char *n, int m, nvs_handle_t *h) { (void)n; (void)m; (void)h; return 1; }
static int nvs_get_i32(int h, const char *k, int32_t *v) { (void)h; (void)k; (void)v; return 1; }
static int nvs_set_i32(int h, const char *k, int32_t v) { (void)h; (void)k; (void)v; return 0; }
static void nvs_commit(int h) { (void)h; }
static void nvs_close(int h) { (void)h; }
H
gcc -Wall -g -fsanitize=address,undefined -I "$d" tools/teste_fuso.c main/fuso.c main/config.c -o "$d/t"
"$d/t"
rm -rf "$d"
