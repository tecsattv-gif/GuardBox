#pragma once
// GuardBox - ligação à ESP32 da ponte Bluetooth do tacógrafo (UART na barra de pinos)
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool     presente;         // a ponte falou nos últimos 6 s
    char     versao[12];       // versão do programa da ponte
    char     estado[12];       // INICIO PROCURA LIGANDO PIN LIGADO SEMALVO ERRO
    char     detalhe[48];
    bool     pede_pin;         // o tacógrafo pede o PIN
    char     numero[8];        // número a confirmar (se houver)
    uint32_t bytes;            // bytes recebidos do tacógrafo desde o arranque
    int64_t  ult_dado_us;      // última vez que chegaram dados (0 = nunca)
    char     vistos[160];      // aparelhos vistos na última procura (nomes)
    char     ult_hex[49];      // início dos últimos dados recebidos (hex)
} ponte_info_t;

void ponte_iniciar(void);
void ponte_info(ponte_info_t *out);
void ponte_enviar_pin(const char *digitos);
void ponte_esquecer(void);
void ponte_procurar(void);
