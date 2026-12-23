#!/bin/sh
# Corre o motor de regras (main/taco.c) no computador, com a placa simulada.
set -e
cd "$(dirname "$0")/.."
d=$(mktemp -d)
for h in esp_log esp_timer nvs esp_partition freertos/FreeRTOS freertos/semphr freertos/task; do
  mkdir -p "$d/$(dirname $h)"; echo '#include "placa.h"' > "$d/$h.h"
done
gcc -Wall -g -fsanitize=address,undefined -I "$d" -I tools/teste_taco -I main tools/teste_taco/teste.c -lm -o "$d/t"
"$d/t"
rm -rf "$d"
