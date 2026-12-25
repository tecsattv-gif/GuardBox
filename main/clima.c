// GuardBox - temperatura do ar no local onde o camião está.
// A placa não tem sensor: pede-a ao Open-Meteo (grátis, sem chave) com a posição do GPS
// arredondada a ~1 km. De 10 em 10 min, ou mais cedo se andou 15 km. É a temperatura do
// ar dada pelo modelo do tempo, não a do asfalto.
#include "clima.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "cJSON.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "gps.h"
#include "net.h"
#include "ota.h"
#include "wifi.h"

static const char *TAG = "clima";

#define SEG 1000000LL
#define ESPERA_ARRANQUE (45 * SEG)     // deixa o Wi-Fi e a verificação da versão acabarem
#define CADA            (600 * SEG)
#define MIN_ENTRE       (300 * SEG)
#define TENTAR_OUTRA    (120 * SEG)
#define VALIDADE        (2400 * SEG)   // sem resposta nova há 40 min: esconde
#define ANDOU_M         15000.0

static volatile int s_graus = 0;
static volatile uint32_t s_quando_s = 0;   // segundos desde o arranque (0 = nunca)
static int64_t s_ult_ok = 0, s_ult_tent = 0;
static double s_lat, s_lon;
static volatile int s_http = 0;            // última resposta (0 = ainda não pediu)

static bool ler_temp(const char *txt, int *graus)
{
    cJSON *j = cJSON_Parse(txt);
    cJSON *c = j ? cJSON_GetObjectItem(j, "current") : NULL;
    cJSON *t = c ? cJSON_GetObjectItem(c, "temperature_2m") : NULL;
    bool ok = cJSON_IsNumber(t) && t->valuedouble > -70 && t->valuedouble < 65;
    if (ok) *graus = (int)lround(t->valuedouble);
    cJSON_Delete(j);
    return ok;
}

static bool e_hora(int64_t us, double lat, double lon)
{
    if (us < ESPERA_ARRANQUE) return false;
    if (s_ult_tent && us - s_ult_tent < TENTAR_OUTRA) return false;
    if (!s_ult_ok) return true;
    if (us - s_ult_ok >= CADA) return true;
    return us - s_ult_ok >= MIN_ENTRE && gps_distance_m(s_lat, s_lon, lat, lon) >= ANDOU_M;
}

// chamada de 5 em 5 s pela tarefa de rede do SpeedGuard: assim nunca há duas ligações
// seguras ao mesmo tempo por causa disto, nem mais uma tarefa a ocupar memória interna
void clima_passo(void)
{
    // só pelo Wi-Fi da placa: a ponte tem pouca memória. E nunca durante uma atualização
    if (!wifi_proprio_ligado() || ota_estado() == OTA_A_DESCARREGAR || ota_estado() == OTA_PRONTA ||
        ota_estado() == OTA_A_VERIFICAR) return;
    gps_data_t g;
    gps_get(&g);
    int64_t us = esp_timer_get_time();
    if (!g.valid || us - g.last_update_us > 3 * SEG || (g.lat == 0 && g.lon == 0)) return;
    if (!e_hora(us, g.lat, g.lon)) return;
    s_ult_tent = us;
    char url[160];
    snprintf(url, sizeof url, "https://api.open-meteo.com/v1/forecast?latitude=%.2f&longitude=%.2f&current=temperature_2m",
             g.lat, g.lon);
    char *b = NULL;
    int graus = 0;
    int st = net_http("GET", url, NULL, &b, NULL, 16 * 1024);
    bool ok = st == 200 && b && ler_temp(b, &graus);
    s_http = ok ? 200 : st == 200 ? -2 : st;
    if (ok) {
        s_ult_ok = us;
        s_lat = g.lat;
        s_lon = g.lon;
        s_graus = graus;
        s_quando_s = (uint32_t)(us / SEG);
    } else ESP_LOGW(TAG, "sem temperatura (%d)", st);
    free(b);
}

bool clima_temp(int *graus)
{
    uint32_t q = s_quando_s;
    if (!q || esp_timer_get_time() - q * SEG > VALIDADE) return false;
    *graus = s_graus;
    return true;
}

// para as Configurações: a temperatura ou porque não há
void clima_texto(char *b, size_t n)
{
    int t;
    int64_t us = esp_timer_get_time();
    gps_data_t g;
    gps_get(&g);
    bool ha = clima_temp(&t);
    if (ha && s_http == 200) snprintf(b, n, "%d°C  •  há %u min", t, (unsigned)((us / SEG - s_quando_s) / 60));
    else if (!wifi_proprio_ligado()) snprintf(b, n, "Sem Wi-Fi: ligue o hotspot do telefone");
    else if (!g.valid || us - g.last_update_us > 3 * SEG) snprintf(b, n, "À espera do GPS");
    else if (s_http == 0) snprintf(b, n, "A pedir…");
    else if (s_http == -2) snprintf(b, n, "O serviço respondeu sem temperatura");
    else if (s_http > 0) snprintf(b, n, "O serviço respondeu com erro %d", s_http);
    else snprintf(b, n, "Sem resposta da internet: tenta de 2 em 2 min");
}
