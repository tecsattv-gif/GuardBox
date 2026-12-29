#pragma once
// Ligação por fios entre a telinha (ESP32-S3) e a plaquinha do Bluetooth (ESP32), a 3 Mbit/s.
// Quadro: A5 5A tipo tam(2) dados crc(2). Usado pelos dois programas.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FIO_BAUD   3000000
#define FIO_FR     256                      // quadros estéreo por bloco (5,8 ms)
#define FIO_BLOCO  (FIO_FR * 4)
#define FIO_MAX    (FIO_BLOCO + 2)

// telinha -> plaquinha
#define FIO_SOM    'P'   // número(2) + 1024 bytes de som (44100 Hz, estéreo, 16 bits)
#define FIO_TEXTO  'T'   // situação(1) + nome da rádio \0 + música \0
#define FIO_NOVO   'I'   // atualização do programa da plaquinha: tamanho(4)
#define FIO_PARTE  'U'   // posição(4) + até FIO_PARTE_N bytes; a plaquinha responde a cada uma
#define FIO_REINICIAR 'Z'
#define FIO_PARTE_N 1008
#define FIO_BT     'B'   // pedido(1) + ordem(1): 1 procurar, 2 ligar a bda(6) + nome \0. Repete-se até a resposta trazer o mesmo pedido
// plaquinha -> telinha
#define FIO_VERSAO 'V'   // versão do programa da plaquinha
#define FIO_FEITO  'R'   // posição que espera a seguir(4) + situação(1): 0 a receber, 1 pronta, 2 falhou
#define FIO_ESTADO 'E'
#define FIO_BTAP   'A'   // fio_ap_t + nome \0: um aparelho Bluetooth de cada vez, às voltas
#define FIO_NOME   'N'   // nome do aparelho Bluetooth
typedef struct __attribute__((packed)) {
    uint8_t versao, flags;                  // flags: 1 = Bluetooth ligado, 2 = o rádio está a receber som, 4 = "ultimo" vale
    uint16_t ultimo;                        // número do último bloco recebido
    uint8_t livres;                         // blocos que ainda cabem
    uint8_t prox, ant;                      // contadores dos botões ▶| e |◀
    uint16_t erros;                         // quadros estragados
} fio_estado_t;

typedef enum { BTS_NADA, BTS_PROCURA, BTS_FEITA, BTS_LIGAR, BTS_LIGADO, BTS_FALHOU } bts_t;
enum { BTA_SOM = 1, BTA_CONHECIDO = 2, BTA_ATUAL = 4 };
typedef struct __attribute__((packed)) {
    uint8_t pedido, sit, total, i, flags;   // sit: bts_t; total = 0: sem aparelho neste quadro
    int8_t rssi;
    uint8_t bda[6];
} fio_ap_t;

typedef struct { int fase; uint8_t tipo; uint16_t tam, n, crc; uint8_t cab[3]; uint8_t d[FIO_MAX]; uint32_t erros; } fio_t;
size_t fio_montar(uint8_t *o, uint8_t tipo, const void *a, size_t na, const void *b, size_t nb);   // o: tam + 7 bytes
// dá um byte; devolve true quando há um quadro bom em f->tipo, f->d, f->tam
bool fio_byte(fio_t *f, uint8_t c);
