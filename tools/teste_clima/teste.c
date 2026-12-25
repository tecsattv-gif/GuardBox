#include <assert.h>
#include <string.h>
#include "../../main/clima.c"
static int64_t us; static double lat = 40.41234, lon = -8.12345; static bool wifi = true, gps = true; static int n, st = 200;
static ota_estado_t ota = OTA_EM_DIA; static char ult[200];
#define R(t) "{\"latitude\":40.4,\"longitude\":-8.1,\"current_units\":{\"time\":\"iso8601\",\"temperature_2m\":\"°C\"},\"current\":{\"time\":\"2026-12-25T13:00\",\"interval\":900,\"temperature_2m\":" t "}}"
static const char *resp = R("12.6");
int64_t esp_timer_get_time(void) { return us; }
void gps_get(gps_data_t *g) { memset(g, 0, sizeof *g); g->valid = gps; g->lat = lat; g->lon = lon; g->last_update_us = us; }
double gps_distance_m(double a, double b, double c, double d) { return hypot((c - a) * 111320, (d - b) * 85000); }
bool wifi_proprio_ligado(void) { return wifi; }
ota_estado_t ota_estado(void) { return ota; }
int net_http(const char *m, const char *u, const char *c, char **r, size_t *l, size_t x) { (void)m; (void)c; (void)l; (void)x; n++; strcpy(ult, u); *r = st > 0 ? strdup(resp) : NULL; return st; }
static void corre(int seg) { for (int i = 0; i < seg; i += 5) { us += 5000000; clima_passo(); } }
int main(void)
{
    int t = 99;
    corre(40); assert(n == 0 && !clima_temp(&t));
    corre(10); assert(n == 1 && clima_temp(&t) && t == 13);
    assert(!strcmp(ult, "https://api.open-meteo.com/v1/forecast?latitude=40.41&longitude=-8.12&current=temperature_2m"));
    corre(590); assert(n == 1); corre(15); assert(n == 2);                       // 10 em 10 min
    lat += 0.2; corre(280); assert(n == 2); corre(30); assert(n == 3);           // andou: 5 min
    resp = R("-0.4"); corre(605); assert(clima_temp(&t) && t == 0);
    resp = R("-7.5"); corre(605); assert(clima_temp(&t) && t == -8);
    int k = n; st = -1; corre(1200); assert(n - k >= 4 && n - k <= 6 && clima_temp(&t) && t == -8);   // falhas: de 2 em 2 min
    corre(1900); assert(!clima_temp(&t));                                         // antiga: esconde
    st = 200; resp = "{\"error\":true}"; corre(200); assert(!clima_temp(&t));
    resp = R("null"); corre(200); assert(!clima_temp(&t)); resp = "<html>"; corre(200); assert(!clima_temp(&t));
    resp = R("21"); k = n; ota = OTA_A_DESCARREGAR; corre(900); assert(n == k);   // nunca durante a atualização
    ota = OTA_A_VERIFICAR; corre(900); assert(n == k);
    ota = OTA_EM_DIA; wifi = false; corre(900); assert(n == k); wifi = true; gps = false; corre(900); assert(n == k);
    gps = true; corre(5); assert(clima_temp(&t) && t == 21);
    char b[80]; clima_texto(b, sizeof b); assert(strstr(b, "21°C"));
    wifi = false; clima_texto(b, sizeof b); assert(strstr(b, "21°C")); us += 2500 * SEG; clima_texto(b, sizeof b); assert(strstr(b, "Sem Wi-Fi"));
    wifi = true; st = -1; corre(10); clima_texto(b, sizeof b); assert(strstr(b, "Sem resposta")); st = 429; corre(125); clima_texto(b, sizeof b); assert(strstr(b, "429"));
    puts("tudo certo"); return 0;
}
