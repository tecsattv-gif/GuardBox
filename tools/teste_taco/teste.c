#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include "../../main/taco.c"
config_t g_cfg = {.fuso = 1};
static int64_t us = 1000000, faltam; static float vel; static jmp_buf sair;
static int64_t utc0 = 1797840000;   // seg 21/12/2026 08:00 UTC
static char falas[4000];
int64_t esp_timer_get_time(void) { return us; }
void vTaskDelay(int x) { (void)x; if (faltam-- <= 0) longjmp(sair, 1); us += 1000000; }
void gps_get(gps_data_t *g) { memset(g, 0, sizeof *g); g->valid = true; g->speed_kmh = vel; g->last_update_us = us; g->lat = 46 + us / 1e6 * vel / 3.6 / 111320; }
int64_t gps_utc(const gps_data_t *g) { (void)g; return utc0 + us / 1000000; }
int64_t config_hora_local(int64_t u) { return u; }
int ponte_tacho_atividade_ate(int m) { (void)m; return -1; }
void audio_falar1(const char *f) { if (strlen(falas) < 3900) { strcat(falas, f); strcat(falas, ";"); } }
static taco_info_t t;
static void corre(int seg, float v) { vel = v; faltam = seg; if (!setjmp(sair)) tarefa(NULL); taco_info(&t); }
static void conduz(double min) { corre((int)(min * 60), 80); }
static void para(double min, taco_ativ_t a) { corre(15, 0); taco_definir_atividade(a); corre((int)(min * 60) - 15, 0); }
static void novo(int fuso) { taco_encerrar_jornada(); us += 12LL * 3600 * 1000000; memset(&s, 0, sizeof s); s.magic = MAGIC; s_nhist = 0; g_cfg.fuso = fuso; falas[0] = 0; corre(60, 0); taco_iniciar_jornada(); corre(1, 0); }
// a placa desliga-se durante seg segundos e volta com a velocidade v
static void religa(int seg, float v, int corre_s) { us += seg * 1000000LL; s_tem_hora = false; s_base_utc = 0; memset(&s_mov, 0, sizeof s_mov); s_parado = true; s_parado_desde = 0; s_pp_t = 0; corre(corre_s, v); }
static int conta_ev(int tipo) { int n = 0; for (int i = 0; i < s_nev; i++) n += s_ev[i].tipo == tipo; return n; }
static bool perto(int32_t a, int32_t b) { if (abs(a - b) <= 60) return true; printf("  tenho %d, esperava %d\n", a, b); return false; }
#define OK(c) do { if (!(c)) { printf("FALHOU linha %d: %s\n", __LINE__, #c); return 1; } } while (0)
int main(void)
{
    s_mx = 1;
    // Europa: 4h30, 45 min, 15 + 30
    novo(1); conduz(280); OK(t.infr_cont == 1 && !t.brasil && t.lim_cont == 16200);
    para(31, TACO_PAUSA); OK(t.cond_cont > 0 && !t.pausa_feita);
    corre(15 * 60, 0); OK(t.cond_cont == 0 && t.pausa_feita);
    conduz(60); para(16, TACO_PAUSA); conduz(60); OK(t.split15); para(31, TACO_PAUSA); OK(t.cond_cont == 0);
    novo(1); conduz(200); OK(t.lim_dia == H(10) && t.red_disp == 3 && perto(t.amp_fim15 - t.inicio, H(15)));
    // Brasil: 5h30 e 30 min
    novo(3); conduz(300); OK(t.brasil && t.infr_cont == 0 && perto(t.falta_pausa, 30 * 60));
    conduz(20); OK(strstr(falas, "pausa_em_15") && t.infr_cont == 0);
    conduz(12); OK(t.infr_cont == 1);
    para(20, TACO_PAUSA); OK(!t.pausa_feita && perto(t.pz_falta, 600) && perto(t.pz_alvo, 1800));
    corre(11 * 60, 0); OK(t.pausa_feita && t.cond_cont == 0);
    // Brasil: pausa dividida 10 + 10 + 10; martelo não conta como pausa
    novo(3); conduz(60); para(10, TACO_PAUSA); conduz(60); para(20, TACO_MARTELO); OK(perto(t.pz_falta, 1200));
    conduz(60); para(10, TACO_PAUSA); conduz(30); OK(perto(t.pz_falta, 600) && t.cond_cont > 0);
    para(8, TACO_PAUSA); OK(!t.pausa_feita && perto(t.pz_alvo, 600)); corre(180, 0); OK(t.pausa_feita && t.cond_cont == 0);
    conduz(5); OK(perto(t.pz_falta, 1800));
    // Brasil: pausa antes de conduzir não adianta a seguinte
    novo(3); para(20, TACO_PAUSA); conduz(30); OK(perto(t.pz_falta, 1800));
    // Brasil: jornada 10 h com carga; amplitude 13 h; sem reduzidos nem extensões
    novo(3); conduz(300); para(31, TACO_PAUSA); para(1, TACO_PAUSA); taco_definir_atividade(TACO_CARGA); corre(290 * 60, 0);
    OK(t.infr_dia == 0 && perto(t.usado_dia, 590 * 60) && perto(t.pode_conduzir, 600));
    corre(12 * 60, 0); OK(t.infr_dia == 1 && t.pode_conduzir == 0);
    OK(t.red_disp == 0 && t.ext_disp == 0 && perto(t.semana_trab, t.usado_dia));
    corre(140 * 60, 0); OK(strstr(falas, "fim_jornada"));
    taco_encerrar_jornada(); taco_info(&t); OK(s.ext_usadas == 0 && s.red_usados == 0);
    // descanso: reabrir conta o tempo fechado na pausa
    novo(3); conduz(60); para(5, TACO_PAUSA); taco_encerrar_jornada(); corre(26 * 60, 0); taco_reabrir_jornada(); corre(2, 0); OK(t.cond_cont == 0);
    // troca a meio: não inventa infrações nem perde a condução
    novo(3); conduz(300); taco_mudar_fuso(1); conduz(5); OK(!t.brasil && t.infr_cont == 0 && t.cond_cont > 300 * 60 && t.falta_pausa < 0);
    taco_mudar_fuso(3); conduz(28); OK(t.infr_cont == 1);
    novo(1); conduz(60); para(20, TACO_PAUSA); taco_mudar_fuso(3); taco_info(&t); OK(perto(t.pz_falta, 600));
    taco_mudar_fuso(1); corre(26 * 60, 0); OK(t.cond_cont == 0);
    // coordenadas: parado e arranque (o GPS simulado marca 46.0 parado e outra coisa a andar)
    novo(1); conduz(30); para(10, TACO_PAUSA); conduz(20); para(5, TACO_CARGA); conduz(3); corre(120, 0);
    int nc = 0, nm = 0;
    for (int i = 0; i < s_nev; i++) {
        if (s_ev[i].tipo >= 10) continue;
        if (s_ev[i].tipo == TACO_CONDUCAO) nc++;
        if (s_ev[i].tipo == TACO_MARTELO) nm++;
        OK(s_ev[i].lat == 46000000);
    }
    OK(nc == 3 && nm >= 1);
    // sem parado conhecido: usa a posição atual; e sem GPS no arranque não inventa
    novo(1); s_pp_t = 0; s_nev = 0; s.atividade = TACO_MARTELO; vel = 80; s_parado = false; corre(3, 80); OK(s_nev == 1 && s_ev[0].lat > 46000000 && s_ev[0].lat != TEV_SEM_POS);
    s_ev[0].lat = TEV_SEM_POS; corre(90, 80); s_ev[0].lat = TEV_SEM_POS; corre(5, 80); OK(s_ev[0].lat == TEV_SEM_POS);
    // placa desligada em andamento: continua condução, sem pausas nem martelo inventados
    int gaps[] = {10, 40, 170, 295};
    for (int i = 0; i < 4; i++) {
        novo(1); conduz(60); int ne = s_nev; int32_t c0 = t.cond_dia, p0 = t.pausa_dia, m0 = t.trab_dia;
        religa(gaps[i], 80, 60);
        OK(s_nev == ne && t.atividade == TACO_CONDUCAO && t.pausa_dia == p0 && t.trab_dia == m0);
        OK(abs(t.cond_dia - c0 - gaps[i] - 60) <= 2 && t.cond_cont == t.cond_dia);
    }
    // três seguidas, como em 25/12
    novo(1); conduz(60); for (int i = 0; i < 3; i++) { religa(50, 80, 120); } OK(conta_ev(TACO_PAUSA) == 0 && conta_ev(TACO_CONDUCAO) == 1);
    // a condução do bocado desligado também chega ao limite das 4h30
    novo(1); conduz(268); OK(t.infr_cont == 0); religa(180, 80, 5); OK(t.infr_cont == 1);
    // volta parado, ou passado muito tempo: pausa, como antes
    novo(1); conduz(60); religa(120, 0, 60); OK(conta_ev(TACO_PAUSA) == 1 && t.atividade == TACO_PAUSA && t.pausa_dia >= 120);
    novo(1); conduz(60); religa(400, 80, 60); OK(conta_ev(TACO_PAUSA) == 1 && t.atividade == TACO_CONDUCAO && perto(t.pausa_dia, 400));
    novo(1); conduz(60); religa(46 * 60, 80, 60); OK(t.cond_cont <= 61);
    // desligada numa pausa: a pausa continua, mesmo voltando a andar logo
    novo(1); conduz(60); para(10, TACO_PAUSA); religa(200, 80, 60); OK(conta_ev(TACO_PAUSA) == 1 && perto(t.pausa_dia, 800));
    // volta a andar e para logo: martelo
    novo(1); conduz(60); religa(60, 80, 5); corre(30, 0); OK(t.atividade == TACO_MARTELO && conta_ev(TACO_PAUSA) == 0);
    puts("tudo certo");
    return 0;
}
