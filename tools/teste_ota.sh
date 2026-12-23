#!/bin/sh
# Corre main/ota.c no computador, com um servidor e um Wi-Fi que falham.
set -e
cd "$(dirname "$0")/.."
d=$(mktemp -d)
for h in cJSON esp_crt_bundle esp_http_client esp_https_ota esp_log esp_ota_ops esp_system esp_timer freertos/FreeRTOS freertos/task; do
  mkdir -p "$d/$(dirname $h)"; echo '#include "placa.h"' > "$d/$h.h"
done
gcc -Wall -g -fsanitize=address,undefined -I "$d" -I tools/teste_ota -I main tools/teste_ota/teste.c -o "$d/t"
"$d/t"
rm -rf "$d"
