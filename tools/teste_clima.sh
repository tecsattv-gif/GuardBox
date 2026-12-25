#!/bin/sh
# Corre main/clima.c no computador. Uso: tools/teste_clima.sh <pasta com cJSON.c e cJSON.h>
set -e
cd "$(dirname "$0")/.."
cj=${1:?indique a pasta do cJSON}
d=$(mktemp -d)
mkdir -p "$d/freertos"
for h in esp_log esp_timer freertos/FreeRTOS freertos/task; do echo '#include "placa.h"' > "$d/$h.h"; done
cp "$cj/cJSON.h" "$d/"
gcc -Wall -g -fsanitize=address,undefined -I "$d" -I tools/teste_clima -I main tools/teste_clima/teste.c "$cj/cJSON.c" -lm -o "$d/t"
"$d/t"
rm -rf "$d"
