#pragma once
// GuardBox - atualização automática pelo Wi-Fi (versões publicadas no GitHub)
#include <stdbool.h>

typedef enum {
    OTA_PARADO = 0,
    OTA_A_VERIFICAR,
    OTA_EM_DIA,          // já tem a versão mais recente
    OTA_DISPONIVEL,      // há versão nova: esperar autorização no ecrã
    OTA_A_DESCARREGAR,
    OTA_ERRO,
    OTA_PRONTA,          // instalada: reinicia assim que o camião parar
} ota_estado_t;

void ota_iniciar(const char *versao_atual);   // verifica ao ligar o Wi-Fi e de 6 em 6 horas
void ota_verificar_agora(void);
void ota_aceitar(void);          // o utilizador tocou em "Atualizar"
bool ota_aceite(void);           // já autorizada (à espera do Wi-Fi para começar)
void ota_movimento(bool gps_ok, float kmh);   // chamar várias vezes por segundo
bool ota_parado(void);           // camião parado (é preciso para perguntar e para reiniciar)
void ota_recusar(void);          // "Agora não" (volta a perguntar no próximo arranque)
ota_estado_t ota_estado(void);
const char *ota_versao_nova(void);
int ota_progresso(void);         // 0..100 durante a descarga
int ota_tentativa(void);         // 1 = primeira; mais = a ligação caiu e continuou
const char *ota_erro(void);
void ota_marcar_valida(void);    // chamar quando a versão nova arrancou bem
