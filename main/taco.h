#pragma once
// GuardBox - TacoGuard: tempos de condução e descanso (Regulamento CE 561/2006)
// a partir do GPS, ou as do Brasil (Lei 13.103/2015) com o fuso Brasil. A jornada abre-se à mão; o resto é automático.
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    TACO_DESCANSO = 0,   // jornada fechada
    TACO_CONDUCAO,
    TACO_MARTELO,        // outro trabalho
    TACO_PAUSA,
    TACO_CARGA,          // carga/descarga (conta como trabalho)
} taco_ativ_t;

typedef struct {
    bool     tem_hora;        // já houve hora do GPS
    bool     aberta;          // jornada aberta
    taco_ativ_t atividade;
    int64_t  agora;           // UTC
    int64_t  inicio;          // início da jornada (UTC)
    int64_t  fim_anterior;    // fim da última jornada (UTC, 0 = nenhuma)
    int32_t  cond_dia, trab_dia, pausa_dia;   // segundos na jornada
    int32_t  cond_cont;       // condução desde a última pausa válida
    int32_t  seg_atual;       // duração da atividade atual (s)
    bool     split15;         // já fez os primeiros 15 min da pausa repartida
    bool     pausa_feita;     // a pausa em curso já completou (45 min, ou 30 na 2.ª parte)
    float    km_dia;
    int32_t  lim_dia;         // 9 h ou 10 h (se ainda há extensões)
    int      ext_disp;        // extensões de 10 h disponíveis esta semana (0..2)
    int      red_disp;        // descansos reduzidos de 9 h disponíveis (0..3)
    int64_t  amp_fim13, amp_fim15;   // fim da amplitude (UTC)
    int32_t  pode_conduzir;   // segundos (o mínimo entre 4h30, limite do dia e amplitude)
    int32_t  falta_pausa;     // segundos até a pausa obrigatória
    int32_t  semana_cond, duas_semanas_cond;
    int      infr_vel, infr_cont, infr_dia;
    bool     parado;          // camião parado agora
    int64_t  parado_desde;    // UTC
    bool     pede_inicio;     // está a andar com a jornada fechada
    bool     pode_reabrir;    // a última jornada pode ser reaberta
    bool     brasil;          // regras do Brasil (senão, as da Europa)
    int32_t  lim_cont;        // condução contínua máxima: 4h30 ou 5h30
    int32_t  pz_alvo;         // duração que a pausa em curso tem de ter para ficar completa
    int32_t  pz_falta;        // pausa que ainda falta fazer (Brasil: os 30 min podem dividir-se)
    int32_t  usado_dia;       // o que conta para lim_dia (Europa: condução; Brasil: condução + trabalho)
    int32_t  semana_trab;     // condução + trabalho na semana
} taco_info_t;

typedef struct {
    int64_t inicio, fim;      // UTC
    int32_t cond, trab, pausa;
    float   km;
    uint8_t infr;
    uint8_t _r[3];
} taco_dia_t;

void taco_iniciar(void);                 // depois do GPS e da NVS
void taco_info(taco_info_t *out);
void taco_iniciar_jornada(void);
void taco_encerrar_jornada(void);
void taco_reabrir_jornada(void);
void taco_definir_atividade(taco_ativ_t a);   // pausa / martelo / carga (com o camião parado)
void taco_mudar_fuso(int fuso);         // muda g_cfg.fuso e, com ele, as regras (Europa / Brasil)
void taco_infracao_velocidade(void);
int  taco_historico(taco_dia_t *out, int max); // mais recente primeiro
bool taco_apagar_jornada(int64_t inicio);      // apaga do histórico (a jornada aberta não)
bool taco_desfazer_apagar(void);               // repõe a última apagada
void taco_esquecer_apagada(void);              // fim do tempo para desfazer

// registo do que se fez na jornada: mudanças de atividade e infrações
#define TEV_SEM_POS INT32_MAX
enum { TEV_INFR_VEL = 10, TEV_INFR_PAUSA = 11, TEV_INFR_DIA = 12 };
typedef struct {
    int32_t t;        // segundos desde o início da jornada
    uint8_t tipo;     // taco_ativ_t (início dessa atividade) ou TEV_INFR_*
    uint8_t _r[3];
    int32_t lat, lon; // onde começou, em milionésimos de grau (TEV_SEM_POS = não se sabe)
} taco_evento_t;

// eventos de uma jornada: idx = -1 é a jornada aberta (fim = agora), 0.. = histórico.
// Devolve o número de eventos (0 se a jornada é anterior ao registo) ou -1 se não existe.
int  taco_eventos(int idx, taco_dia_t *dia, taco_evento_t *out, int max);
