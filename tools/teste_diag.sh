#!/bin/sh
# Corre main/diag.c no computador, com reinícios simulados.
set -e
cd "$(dirname "$0")/.."
d=$(mktemp -d)
for h in esp_attr esp_heap_caps esp_log esp_system esp_timer nvs esp_private/panic_internal freertos/FreeRTOS freertos/task; do
  mkdir -p "$d/$(dirname $h)"; echo '#include "placa.h"' > "$d/$h.h"
done
gcc -Wall -g -fsanitize=address,undefined -I "$d" -I tools/teste_diag -I main tools/teste_diag/teste.c -o "$d/t"
"$d/t"
rm -rf "$d"
