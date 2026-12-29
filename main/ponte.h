#pragma once
// GuardBox - ligação à ESP32 da ponte (barra de pinos, UART a 921600 baud).
// A ponte faz duas coisas: Bluetooth com o tacógrafo VDO e, desde a 0.7.0,
// internet pelo Wi-Fi dela (o Wi-Fi do ESP32-C6 da placa não apanha redes).
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    bool     presente;         // a ponte falou nos últimos 6 s
    char     versao[12];       // versão do programa da ponte
    char     estado[12];       // tacógrafo: INICIO PROCURA LIGANDO PIN LIGADO SEMALVO ERRO
    char     detalhe[96];
    bool     pede_pin;         // o tacógrafo pede o PIN
    char     numero[8];        // número a confirmar (se houver)
    uint32_t bytes;            // bytes recebidos do tacógrafo desde o arranque
    int64_t  ult_dado_us;      // última vez que chegaram dados (0 = nunca)
    char     vistos[160];      // aparelhos vistos na última procura (nomes)
    char     ult_hex[49];      // início dos últimos dados recebidos (hex)
    char     wifi[10];         // Wi-Fi da ponte: SEMREDE LIGANDO LIGADO FALHOU
    int      wifi_rssi;
    char     wifi_ssid[33];
    char     ota[24];          // atualização da própria ponte (texto curto)
    char     ult_erro[96];     // 0.8.5: último erro da ligação ao tacógrafo (fica no ecrã)
} ponte_info_t;

typedef struct {
    char ssid[33];
    int8_t rssi;
    bool protegida;
} ponte_rede_t;

void ponte_iniciar(bool com_fios);   // false = os fios são da rádio; só recebe o tacógrafo pelo telefone
void ponte_info(ponte_info_t *out);
void ponte_enviar_pin(const char *digitos);
void ponte_esquecer(void);
void ponte_procurar(void);

// ---- Wi-Fi da ponte
bool ponte_wifi_ligado(void);
int8_t ponte_wifi_rssi(void);
// Rede que a ponte deve usar (a mesma que se escolhe no ecrã Wi-Fi).
// forcar = reenviar mesmo que a ponte já tenha esse nome de rede (senha nova).
void ponte_wifi_config(const char *ssid, const char *pass, bool forcar);
bool ponte_wifi_procurar(void);
bool ponte_wifi_a_procurar(void);
int  ponte_wifi_resultados(ponte_rede_t *out, int max);

// ---- internet pela ponte
// Faz um pedido HTTPS pela ponte. Os dados chegam aos pedaços a cb (pode ser NULL).
// Devolve o código HTTP, ou -1 se falhou (sem ponte, sem Wi-Fi, dados estragados).
typedef bool (*ponte_dados_cb)(void *ctx, const uint8_t *d, size_t n);   // false = parar
int ponte_http(const char *metodo, const char *url, const char *corpo,
               ponte_dados_cb cb, void *ctx, long long *tamanho);
// Pede à ponte que se atualize com a versão publicada <tag> (ex.: "v0.7.0").
void ponte_atualizar_ponte(const char *tag);

// ---- dados do tacógrafo (0.8.3: a ponte 0.3.0 fala BLE com o DTCO 4.1)
// Último valor de um dado (DID da ISO 16844-7) recebido há menos de max_s segundos.
// Devolve o número de bytes (0 se não há valor recente).
int  ponte_tacho_valor(uint16_t did, uint8_t *out, int max, int max_s);
// Tempo em minutos (dados de 2 bytes); false se não há valor recente/válido.
bool ponte_tacho_minutos(uint16_t did, int *min);
// Atividade do motorista 1 segundo o tacógrafo: 0 descanso, 1 disponível,
// 2 trabalho, 3 condução; -1 se não há dados recentes.
int  ponte_tacho_atividade(void);
// O mesmo, mas só se o dado chegou há menos de max_s segundos.
int  ponte_tacho_atividade_ate(int max_s);
// Pede à ponte, uns segundos depois de arrancar, que se atualize para <tag>
// (ex.: "v0.8.3"). Enquanto ela se atualiza, os pedidos à internet esperam.
void ponte_auto_atualizar(const char *tag);
// 0.8.8: os dados do tacógrafo estão a chegar pelo Wi-Fi da própria placa (sem a ponte)
bool ponte_tacho_pela_placa(void);
