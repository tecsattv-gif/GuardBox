#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool     valid;        // RMC status 'A'
    double   lat;          // graus decimais
    double   lon;          // graus decimais
    float    speed_kmh;    // velocidade em km/h
    float    course_deg;   // rumo em graus
    uint8_t  sats;         // satelites em uso (GGA)
    uint8_t  fix_quality;  // 0 = sem fix
    float    hdop;
    uint8_t  hour, min, sec;     // UTC
    uint8_t  day, month;         // UTC
    uint16_t year;               // UTC
    int64_t  last_update_us;     // esp_timer_get_time() da ultima frase valida
} gps_data_t;

// Inicia UART, configura o u-blox M10 (115200, 10 Hz, modo automovel,
// GPS+Galileo+GLONASS+BeiDou) e arranca a tarefa de leitura.
void gps_start(void);

// Copia os dados mais recentes (thread-safe).
void gps_get(gps_data_t *out);

// Distancia em metros entre dois pontos (haversine).
double gps_distance_m(double lat1, double lon1, double lat2, double lon2);

// hora UTC do GPS em segundos desde 1970 (0 se ainda sem data)
int64_t gps_utc(const gps_data_t *g);

// rumo (graus, 0 = norte) de 1 para 2
double gps_rumo(double lat1, double lon1, double lat2, double lon2);
