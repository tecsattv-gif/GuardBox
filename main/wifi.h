#pragma once
// GuardBox - Wi-Fi pelo ESP32-C6 (ESP-Hosted por SDIO)
#include <stdbool.h>
#include <stdint.h>

#define WIFI_MAX_REDES 20

typedef struct {
    char ssid[33];
    int8_t rssi;
    bool protegida;
} wifi_rede_t;

typedef enum {
    WIFI_DESLIGADO = 0,   // sem rede guardada
    WIFI_A_LIGAR,
    WIFI_LIGADO,
    WIFI_FALHOU,          // palavra-passe errada / rede não encontrada (tenta de novo sozinho)
    WIFI_ERRO_CHIP,       // o C6 não respondeu
} wifi_estado_t;

void wifi_iniciar(void);                      // liga o rádio e entra na rede guardada
bool wifi_procurar(void);                     // começa a procurar redes (assíncrono)
bool wifi_a_procurar(void);
int  wifi_resultados(wifi_rede_t *out, int max);   // redes encontradas na última procura
void wifi_ligar(const char *ssid, const char *pass);   // guarda e liga
void wifi_esquecer(void);
wifi_estado_t wifi_estado(void);          // ligado pelo Wi-Fi próprio OU pelo da ponte
bool wifi_proprio_ligado(void);           // só o Wi-Fi do ESP32-C6
const char *wifi_ssid(void);                  // rede guardada ("" se nenhuma)
int8_t wifi_rssi(void);
bool wifi_arranque_terminado(void);          // o C6 já arrancou (ou falhou)
const char *wifi_diag(void);                  // texto de diagnóstico (versão do C6, última procura)
