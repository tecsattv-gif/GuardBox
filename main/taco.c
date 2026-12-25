// GuardBox - TacoGuard (motor de regras), como o app TacoGuard:
// - a jornada abre-se à mão (o GuardBox não abre sozinho);
// - a andar = condução; ao parar entra logo em martelo (como o tacógrafo),
//   o motorista muda para pausa ou carga no cartão do ecrã;
// - pausa de 45 min (ou 15 + 30) recomeça as 4h30;
// - limite diário 9 h (10 h duas vezes por semana);
// - amplitude 13 h (15 h com descanso reduzido, três vezes entre descansos semanais);
// - 56 h por semana e 90 h em duas semanas.
// Com o fuso Brasil valem as da Lei 13.103/2015 (com a decisão do STF na ADI 5322):
// - 5h30 de condução contínua; pausa de 30 min, que se pode dividir. A contagem só
//   recomeça com os 30 min completos (mais apertado do que a lei, nunca menos);
// - jornada de 8 h + 2 h extra: conta condução, martelo e carga (a espera também);
// - 11 h de descanso seguidas em cada 24 h: amplitude 13 h, sem reduzidos.
// Tudo fica na NVS; se a placa desligar (ignição), o tempo desligado conta
// como a atividade em que estava. Condução: se foram até 5 min e o camião já vem a
// andar quando a placa volta, continua condução; senão passa a pausa.
#include "taco.h"

#include <math.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "esp_partition.h"

#include "audio.h"
#include "config.h"
#include "gps.h"
#include "mov.h"
#include "ponte.h"
#include "tacopos.h"

static const char *TAG = "taco";

#define H(x) ((int32_t)((x) * 3600))
#define MINUTOS(x) ((int32_t)((x) * 60))
#define MAX_HIST 28
#define DESLIGADO_CURTO MINUTOS(5)   // até aqui, e a andar ao voltar, foi sempre condução
#define MAGIC 0x54414331u   // "TAC1"
// registo de cada jornada: um setor de 4 KB por jornada na partição "storage",
// gravado diretamente (sem sistema de ficheiros: não há formatação no arranque)
#define SETOR 4096
#define REG_MAGIC 0x4A524E31u   // "JRN1"

typedef struct {
    uint32_t magic;
    uint8_t aberta, atividade, split15, ext_usadas, red_usados, avisos;
    uint8_t _r[2];
    int64_t inicio, fim_anterior, ultimo_t, inicio_ativ;
    int32_t cond_dia, trab_dia, pausa_dia, cond_cont;
    int32_t semana;
    float km_dia;
    int16_t infr_vel, infr_cont, infr_dia;
    int16_t pz_br;   // Brasil: segundos de pausa já feitos dos 30 min (era reserva, sempre 0)
} estado_t;

static estado_t s;
static taco_dia_t s_hist[MAX_HIST];
static int s_nhist = 0;
static SemaphoreHandle_t s_mx;
static taco_evento_t s_ev[MAX_EV];   // registo da jornada aberta
static int s_nev = 0;
static const esp_partition_t *s_part = NULL;

typedef struct {
    uint32_t magic;
    uint32_t n;
    int64_t inicio;
} reg_cab_t;

// detecção de movimento
static mov_t s_mov;
static bool s_parado = true;
static int64_t s_parado_desde = 0;
static bool s_pede_inicio = false;
static bool s_tem_hora = false;
static int64_t s_base_utc = 0, s_base_us = 0;
static bool s_falou_parado = false;

// avisos (bits de s.avisos): já falados nesta jornada/troço
// AV_PZ_FEITA: a pausa deste troço já completou (45, ou 15+30). Fica gravado com o resto
// do estado, para não se perder se a placa desligar a meio da pausa
enum { AV_PAUSA15 = 1, AV_PAUSA = 2, AV_DIA = 4, AV_AMP = 8, AV_PZ_FEITA = 16 };

// ------------------------------------------------------------------ NVS
static void guardar(void)
{
    nvs_handle_t h;
    if (nvs_open("taco", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "estado", &s, sizeof s);
    nvs_set_blob(h, "hist", s_hist, sizeof(taco_dia_t) * s_nhist);
    static ev_grav_t g[MAX_EV];
    static pos_bloco_t pb;
    ev_para_grav(s_ev, s_nev, g);
    size_t tp = pos_juntar(&pb, s.inicio, s_ev, s_nev);
    if (s_nev > 0) nvs_set_blob(h, "ev", g, sizeof(ev_grav_t) * s_nev);
    else nvs_erase_key(h, "ev");
    if (tp > 0) nvs_set_blob(h, "evpos", &pb, tp);   // 0.8.23: onde parou
    else nvs_erase_key(h, "evpos");
    nvs_commit(h);
    nvs_close(h);
}

static void carregar(void)
{
    memset(&s, 0, sizeof s);
    s.magic = MAGIC;
    nvs_handle_t h;
    if (nvs_open("taco", NVS_READONLY, &h) != ESP_OK) return;
    size_t n = sizeof s;
    estado_t t;
    if (nvs_get_blob(h, "estado", &t, &n) == ESP_OK && n == sizeof t && t.magic == MAGIC) s = t;
    n = sizeof s_hist;
    if (nvs_get_blob(h, "hist", s_hist, &n) == ESP_OK) s_nhist = n / sizeof(taco_dia_t);
    static ev_grav_t g[MAX_EV];
    static pos_bloco_t pb;
    n = sizeof g;
    if (nvs_get_blob(h, "ev", g, &n) == ESP_OK) s_nev = n / sizeof(ev_grav_t);
    ev_de_grav(g, s_nev, s_ev);
    n = sizeof pb;
    if (nvs_get_blob(h, "evpos", &pb, &n) == ESP_OK) pos_repor(&pb, n, s.inicio, s_ev, s_nev);
    nvs_close(h);
    ESP_LOGI(TAG, "jornada %s, %d dias no historico", s.aberta ? "aberta" : "fechada", s_nhist);
}

// ------------------------------------------------------------------ registo da jornada
static void ev_add(uint8_t tipo, int64_t quando)
{
    if (!s.aberta) return;
    int32_t t = (int32_t)(quando - s.inicio);
    if (t < 0) t = 0;
    if (tipo < 10) {
        int u = -1;   // última mudança de atividade
        for (int i = s_nev - 1; i >= 0; i--) if (s_ev[i].tipo < 10) { u = i; break; }
        if (u >= 0 && s_ev[u].tipo == tipo) return;
        if (u >= 0 && s_ev[u].t >= t) {   // a escolha vale desde que parou: substitui
            s_ev[u].tipo = tipo;
            int p = -1;
            for (int i = u - 1; i >= 0; i--) if (s_ev[i].tipo < 10) { p = i; break; }
            if (p >= 0 && s_ev[p].tipo == tipo) {   // ficou igual à anterior: junta
                memmove(&s_ev[u], &s_ev[u + 1], sizeof(taco_evento_t) * (s_nev - u - 1));
                s_nev--;
            }
            return;
        }
    }
    if (s_nev >= MAX_EV) return;
    s_ev[s_nev].t = t;
    s_ev[s_nev].tipo = tipo;
    s_ev[s_nev].lat = s_ev[s_nev].lon = TEV_SEM_POS;
    s_nev++;
}

// Onde começou a atividade em curso (uma vez por atividade).
// Parado (pausa, martelo, carga): a posição de agora; se não havia sinal ao parar, fica
// a primeira boa enquanto continua parado.
// Condução: o último sítio onde esteve parado, que é de onde arrancou (só se percebe que
// anda uns metros depois). Sem isso, a posição de agora, mas só no primeiro minuto.
static double s_pp_lat, s_pp_lon;    // última posição parado
static int64_t s_pp_t = 0;           // e a hora dela

static void ev_posicao(bool parado, bool boa, double lat, double lon, int64_t agora)
{
    if (parado && boa) { s_pp_lat = lat; s_pp_lon = lon; s_pp_t = agora; }
    if (!s.aberta) return;
    for (int i = s_nev - 1; i >= 0; i--) {
        if (s_ev[i].tipo >= 10) continue;
        if (s_ev[i].lat != TEV_SEM_POS) return;
        if (s_ev[i].tipo == TACO_CONDUCAO) {
            int64_t ini = s.inicio + s_ev[i].t;
            if (parado || agora - ini > 60) return;
            if (s_pp_t > 0 && ini >= s_pp_t && ini - s_pp_t <= 120) { lat = s_pp_lat; lon = s_pp_lon; }
            else if (!boa) return;
        } else if (!parado || !boa) return;
        s_ev[i].lat = (int32_t)lround(lat * 1e6);
        s_ev[i].lon = (int32_t)lround(lon * 1e6);
        return;
    }
}

static int ev_slots(void)
{
    if (!s_part) return 0;
    int n = (int)(s_part->size / SETOR);
    return n < MAX_HIST ? n : MAX_HIST;
}

// setor da jornada <inicio> (-1 = não há)
static int ev_slot_de(int64_t inicio)
{
    for (int i = 0; i < ev_slots(); i++) {
        reg_cab_t c;
        if (esp_partition_read(s_part, (size_t)i * SETOR, &c, sizeof c) == ESP_OK &&
            c.magic == REG_MAGIC && c.inicio == inicio) return i;
    }
    return -1;
}

static void ev_gravar_de(int64_t inicio, const taco_evento_t *ev, int nev);
static void ev_gravar(int64_t inicio) { ev_gravar_de(inicio, s_ev, s_nev); }

static void ev_gravar_de(int64_t inicio, const taco_evento_t *ev, int nev)
{
    if (!s_part || nev <= 0) return;
    int slot = ev_slot_de(inicio);
    if (slot < 0) {   // setor vazio, ou o da jornada mais antiga
        int64_t mais_antiga = INT64_MAX;
        for (int i = 0; i < ev_slots(); i++) {
            reg_cab_t c;
            if (esp_partition_read(s_part, (size_t)i * SETOR, &c, sizeof c) != ESP_OK) continue;
            if (c.magic != REG_MAGIC) { slot = i; break; }
            if (c.inicio < mais_antiga) { mais_antiga = c.inicio; slot = i; }
        }
    }
    if (slot < 0) return;
    static uint8_t buf[POS_NO_SETOR];
    static pos_bloco_t pb;
    _Static_assert(sizeof(reg_cab_t) + sizeof(ev_grav_t) * MAX_EV <= POS_NO_SETOR, "eventos no setor");
    _Static_assert(POS_NO_SETOR + sizeof(pos_bloco_t) <= SETOR, "posicoes no setor");
    _Static_assert(sizeof(pos_bloco_t) % 16 == 0, "bloco alinhado a 16");
    reg_cab_t c = {.magic = REG_MAGIC, .n = (uint32_t)nev, .inicio = inicio};
    memcpy(buf, &c, sizeof c);
    ev_para_grav(ev, nev, (ev_grav_t *)(buf + sizeof c));
    size_t tam = (sizeof c + sizeof(ev_grav_t) * nev + 15) & ~15u;
    size_t tp = (pos_juntar(&pb, inicio, ev, nev) + 15) & ~15u;
    if (esp_partition_erase_range(s_part, (size_t)slot * SETOR, SETOR) != ESP_OK ||
        esp_partition_write(s_part, (size_t)slot * SETOR, buf, tam) != ESP_OK ||
        (tp > 0 && esp_partition_write(s_part, (size_t)slot * SETOR + POS_NO_SETOR, &pb, tp) != ESP_OK))
        ESP_LOGW(TAG, "nao consegui gravar o registo da jornada");
}

static int ev_ler(int64_t inicio, taco_evento_t *out, int max)
{
    int slot = ev_slot_de(inicio);
    if (slot < 0) return 0;
    reg_cab_t c;
    esp_partition_read(s_part, (size_t)slot * SETOR, &c, sizeof c);
    int n = (int)c.n;
    if (n > max) n = max;
    if (n > MAX_EV) n = MAX_EV;
    if (n < 0) n = 0;
    static ev_grav_t g[MAX_EV];
    static pos_bloco_t pb;
    if (esp_partition_read(s_part, (size_t)slot * SETOR + sizeof c, g, sizeof(ev_grav_t) * n) != ESP_OK) return 0;
    ev_de_grav(g, n, out);
    if (esp_partition_read(s_part, (size_t)slot * SETOR + POS_NO_SETOR, &pb, sizeof pb) == ESP_OK)
        pos_repor(&pb, sizeof pb, inicio, out, n);   // jornadas de antes da 0.8.23 não têm
    return n;
}

static void ev_apagar(int64_t inicio)
{
    int slot = ev_slot_de(inicio);
    if (slot >= 0) esp_partition_erase_range(s_part, (size_t)slot * SETOR, SETOR);
}

// ------------------------------------------------------------------ reparo dos totais
// Até à 0.8.8, tocar em Pausa logo a seguir a ligar a placa (antes de o GPS dar a
// hora) passava o tempo "desde 1970" do martelo para a pausa (ex.: pausas 499240h).
// Se os totais não cabem na amplitude, refazem-se a partir do registo da jornada.
static bool totais_estragados(int32_t cond, int32_t trab, int32_t pausa, int32_t amp)
{
    if (cond < 0 || trab < 0 || pausa < 0) return true;
    return (int64_t)cond + trab + pausa > (int64_t)amp + 120;
}

static void reparar_totais(const taco_evento_t *ev, int n, int32_t amp,
                           int32_t *cond, int32_t *trab, int32_t *pausa)
{
    if (amp < 0) amp = 0;
    if (*cond < 0) *cond = 0;
    if (*cond > amp) *cond = amp;
    int32_t tot[5] = {0};
    int32_t t0 = 0;
    int ativ = -1;
    for (int i = 0; i <= n; i++) {
        if (i < n && ev[i].tipo >= 10) continue;
        int32_t t1 = i == n ? amp : ev[i].t;
        if (t1 > amp) t1 = amp;
        if (t1 < t0) t1 = t0;
        if (ativ >= 0 && ativ < 5) tot[ativ] += t1 - t0;
        if (i == n) break;
        t0 = t1;
        ativ = ev[i].tipo;
    }
    if (n > 0) {
        *trab = tot[TACO_MARTELO] + tot[TACO_CARGA];
        *pausa = tot[TACO_PAUSA];
    } else {   // sem registo: o martelo fica, a pausa é o resto
        if (*trab < 0 || *trab > amp - *cond) *trab = amp - *cond;
        *pausa = amp - *cond - *trab;
    }
    if ((int64_t)*cond + *trab + *pausa > amp) {   // o registo não bate certo: a pausa é o resto
        *pausa = amp - *cond - *trab;
        if (*pausa < 0) { *pausa = 0; *trab = amp - *cond; }
    }
    ESP_LOGW(TAG, "totais reparados: cond %ld trab %ld pausa %ld (amplitude %ld)",
             (long)*cond, (long)*trab, (long)*pausa, (long)amp);
}

static void reparar_historico(void)
{
    static taco_evento_t ev[MAX_EV];
    bool mudou = false;
    for (int i = 0; i < s_nhist; i++) {
        taco_dia_t *d = &s_hist[i];
        int32_t amp = (int32_t)(d->fim - d->inicio);
        if (!totais_estragados(d->cond, d->trab, d->pausa, amp)) continue;
        int n = ev_ler(d->inicio, ev, MAX_EV);
        reparar_totais(ev, n, amp, &d->cond, &d->trab, &d->pausa);
        mudou = true;
    }
    if (mudou) guardar();
}

static void reparar_aberta(int64_t agora)
{
    if (!s.aberta || agora <= s.inicio) return;
    int32_t amp = (int32_t)(agora - s.inicio);
    if (!totais_estragados(s.cond_dia, s.trab_dia, s.pausa_dia, amp)) return;
    reparar_totais(s_ev, s_nev, amp, &s.cond_dia, &s.trab_dia, &s.pausa_dia);
    guardar();
}

// ------------------------------------------------------------------ regras
static int32_t semana_de(int64_t utc)   // semana que começa à segunda-feira 00:00 (hora local)
{
    int64_t dias = config_hora_local(utc) / 86400;
    return (int32_t)((dias + 3) / 7);   // 1970-01-01 foi quinta-feira
}

static void verificar_semana(int64_t agora)
{
    int32_t w = semana_de(agora);
    // passar de fuso no domingo à noite pode voltar à semana anterior: não é semana nova
    if (w == s.semana - 1) return;
    if (w != s.semana) {
        s.semana = w;
        s.ext_usadas = 0;
        // descansos reduzidos: três entre descansos semanais (aproximação: por semana)
        s.red_usados = 0;
    }
}

#define PAUSA_BR MINUTOS(30)
static bool br(void) { return fuso_brasil(g_cfg.fuso); }
static int32_t lim_cont(void) { return br() ? H(5.5) : H(4.5); }
static int32_t usado_dia(void) { return br() ? s.cond_dia + s.trab_dia : s.cond_dia; }

static void somar_pz_br(int64_t seg)
{
    if (seg <= 0) return;
    int64_t t = s.pz_br + seg;
    s.pz_br = (int16_t)(t > PAUSA_BR ? PAUSA_BR : t);
}

static void pausa_valida(void)
{
    s.pz_br = 0;
    s.cond_cont = 0;
    s.split15 = 0;
    s.avisos &= ~(AV_PAUSA15 | AV_PAUSA);
}

// fim de um troço de pausa: 15 min ou mais conta como a 1.ª parte da pausa repartida
static void fim_segmento(int64_t agora)
{
    if (s.atividade == TACO_PAUSA) {
        int32_t seg = (int32_t)(agora - s.inicio_ativ);
        if (!(s.avisos & AV_PZ_FEITA) && seg >= MINUTOS(15)) s.split15 = 1;
    }
    // sem condução desde a última pausa válida não há 1.ª parte: senão uma pausa antes de
    // começar a conduzir fazia valer 30 min em vez de 45 mais tarde
    if (s.cond_cont == 0) { s.split15 = 0; s.pz_br = 0; }
    s.avisos &= ~AV_PZ_FEITA;
}

static void mudar(taco_ativ_t a, int64_t agora)
{
    if (s.atividade == a) return;
    fim_segmento(agora);
    s.atividade = a;
    s.inicio_ativ = agora;
    ev_add(a, agora);
    ESP_LOGI(TAG, "atividade -> %d", a);
}

static int32_t lim_dia(void)
{
    if (br()) return H(10);   // 8 h + 2 h extra
    return (s.ext_usadas < 2 || s.cond_dia > H(9)) ? H(10) : H(9);
}

static void contar(int64_t dt, int64_t agora, float v_kmh)
{
    if (dt <= 0) return;
    switch (s.atividade) {
        case TACO_CONDUCAO:
            s.cond_dia += dt;
            s.cond_cont += dt;
            s.km_dia += v_kmh * dt / 3600.0f;
            break;
        case TACO_MARTELO:
        case TACO_CARGA:
            s.trab_dia += dt;
            break;
        case TACO_PAUSA: {
            s.pausa_dia += dt;
            int32_t seg = (int32_t)(agora - s.inicio_ativ);
            if ((s.avisos & AV_PZ_FEITA) || s.cond_cont == 0) break;
            if (br()) somar_pz_br(dt);
            if (br() ? s.pz_br >= PAUSA_BR : (seg >= MINUTOS(45) || (s.split15 && seg >= MINUTOS(30)))) {
                pausa_valida();
                s.avisos |= AV_PZ_FEITA;
                audio_falar1("pausa_completa");
            }
            break;
        }
        default: break;
    }
}

static void avisos(int64_t agora)
{
    if (!s.aberta) return;
    if (s.atividade == TACO_CONDUCAO) {
        if (s.cond_cont >= lim_cont() - MINUTOS(15) && !(s.avisos & AV_PAUSA15)) {
            s.avisos |= AV_PAUSA15;
            audio_falar1("pausa_em_15_minutos");
        }
        if (s.cond_cont >= lim_cont() && !(s.avisos & AV_PAUSA)) {
            s.avisos |= AV_PAUSA;
            s.infr_cont++;
            ev_add(TEV_INFR_PAUSA, agora);
            audio_falar1("pausa_agora");
        }
    }
    // Europa: só a conduzir; Brasil: o trabalho parado também gasta a jornada
    if ((s.atividade == TACO_CONDUCAO || (br() && s.atividade != TACO_PAUSA)) &&
        usado_dia() >= lim_dia() && !(s.avisos & AV_DIA)) {
        s.avisos |= AV_DIA;
        s.infr_dia++;
        ev_add(TEV_INFR_DIA, agora);
        audio_falar1("conducao_excedida");
    }
    int64_t fim = s.inicio + (!br() && s.red_usados < 3 ? H(15) : H(13));
    if (agora >= fim - MINUTOS(30) && agora < fim && !(s.avisos & AV_AMP)) {
        s.avisos |= AV_AMP;
        audio_falar1("fim_jornada_30_minutos");
    }
}

// hora atual: GPS (se tiver data) ou a última hora do GPS + relógio interno
static int64_t hora_atual(const gps_data_t *g)
{
    int64_t us = esp_timer_get_time();
    int64_t u = (g->valid && (us - g->last_update_us) < 3000000) ? gps_utc(g) : 0;
    if (u > 0) {
        s_base_utc = u;
        s_base_us = g->last_update_us;
        return u;
    }
    if (s_base_utc) return s_base_utc + (us - s_base_us) / 1000000;
    return 0;
}

static void tarefa(void *arg)
{
    (void)arg;
    int ciclos = 0;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        gps_data_t g;
        gps_get(&g);
        int64_t us = esp_timer_get_time();
        bool fresco = g.valid && (us - g.last_update_us) < 3000000;
        float v = fresco ? g.speed_kmh : 0;

        // parado ou a andar: velocidade, deslocamento e tacógrafo (ver mov.h)
        mov_passo(&s_mov, us / 1000000, fresco, g.lat, g.lon, v, ponte_tacho_atividade_ate(10));

        xSemaphoreTake(s_mx, portMAX_DELAY);
        int64_t agora = hora_atual(&g);
        if (agora == 0) { xSemaphoreGive(s_mx); continue; }

        if (!s_tem_hora) {
            s_tem_hora = true;
            // a placa esteve desligada: o tempo desligado conta como a atividade
            // em que estava. Condução vira pausa (com a ignição desligada não há condução),
            // menos se foi só a placa que se desligou: pouco tempo e o camião já a andar
            bool seguiu = false;
            if (s.aberta && s.ultimo_t > 0 && agora > s.ultimo_t) {
                int64_t gap = agora - s.ultimo_t;
                seguiu = s.atividade == TACO_CONDUCAO && gap <= DESLIGADO_CURTO && v >= MOV_KMH_CERTO;
                if (seguiu) {
                    contar(gap, agora, 0);   // os km desse bocado não se sabem
                    ESP_LOGI(TAG, "desligado %lld s em andamento (condução)", (long long)gap);
                } else if (gap > 20) {
                    if (s.atividade == TACO_CONDUCAO) mudar(TACO_PAUSA, s.ultimo_t);
                    contar(gap, agora, 0);
                    ESP_LOGI(TAG, "desligado %lld s (conta como %d)", (long long)gap, s.atividade);
                }
            }
            s.ultimo_t = agora;
            reparar_aberta(agora);
            verificar_semana(agora);
            s_parado = !seguiu;   // se afinal estiver parado, percebe-se em 10 s
            s_parado_desde = agora;
        }
        int64_t dt = agora - s.ultimo_t;
        if (dt < 0 || dt > 120) dt = 1;   // salto de hora: ignora
        s.ultimo_t = agora;

        bool andar = mov_andar(&s_mov);
        bool parar = mov_parar(&s_mov);
        if (andar && s_parado) { s_parado = false; s_falou_parado = false; }
        if (parar && !s_parado) { s_parado = true; s_parado_desde = agora; }

        if (!s.aberta) {
            s_pede_inicio = !s_parado;
        } else {
            s_pede_inicio = false;
            if (!s_parado && s.atividade != TACO_CONDUCAO) mudar(TACO_CONDUCAO, agora);
            if (s_parado && s.atividade == TACO_CONDUCAO) {
                mudar(TACO_MARTELO, s_parado_desde);   // parou: martelo, como o tacógrafo
            }
            if (s_parado && s.atividade == TACO_MARTELO && !s_falou_parado && agora - s_parado_desde >= 60) {
                s_falou_parado = true;
                audio_falar1("caminhao_parado");
            }
            contar(dt, agora, v);
            verificar_semana(agora);
            avisos(agora);
        }
        ev_posicao(s_parado, fresco && (!s_parado || v < 10), g.lat, g.lon, agora);
        bool gravar = (++ciclos % 30) == 0;
        xSemaphoreGive(s_mx);
        if (gravar) {
            xSemaphoreTake(s_mx, portMAX_DELAY);
            guardar();
            xSemaphoreGive(s_mx);
        }
    }
}

// ------------------------------------------------------------------ API
void taco_iniciar(void)
{
    s_mx = xSemaphoreCreateMutex();
    carregar();
    s_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "storage");
    ESP_LOGI(TAG, "registo das jornadas: %s", s_part ? "ok" : "sem particao storage");
    reparar_historico();
    xTaskCreate(tarefa, "taco", 4096, NULL, 4, NULL);
}

static int32_t soma_cond(int64_t desde, bool trab)
{
    int32_t t = 0;
    for (int i = 0; i < s_nhist; i++)
        if (s_hist[i].inicio >= desde) t += s_hist[i].cond + (trab ? s_hist[i].trab : 0);
    return t;
}

void taco_info(taco_info_t *o)
{
    memset(o, 0, sizeof *o);
    xSemaphoreTake(s_mx, portMAX_DELAY);
    o->tem_hora = s_tem_hora;
    o->aberta = s.aberta;
    o->atividade = s.aberta ? (taco_ativ_t)s.atividade : TACO_DESCANSO;
    o->agora = s.ultimo_t;
    o->inicio = s.inicio;
    o->fim_anterior = s.fim_anterior;
    o->cond_dia = s.cond_dia;
    o->trab_dia = s.trab_dia;
    o->pausa_dia = s.pausa_dia;
    o->cond_cont = s.cond_cont;
    o->seg_atual = s.aberta ? (int32_t)(s.ultimo_t - s.inicio_ativ) : (s.fim_anterior ? (int32_t)(s.ultimo_t - s.fim_anterior) : 0);
    o->brasil = br();
    o->split15 = !br() && s.split15 && s.cond_cont > 0;
    o->lim_cont = lim_cont();
    o->usado_dia = usado_dia();
    o->pausa_feita = s.aberta && s.atividade == TACO_PAUSA &&
                     ((s.avisos & AV_PZ_FEITA) || o->seg_atual >= (br() ? PAUSA_BR : MINUTOS(45)));
    if (br()) {
        o->pz_falta = PAUSA_BR - (s.cond_cont > 0 ? s.pz_br : 0);
        o->pz_alvo = s.cond_cont > 0 && !o->pausa_feita ? o->seg_atual + o->pz_falta : PAUSA_BR;
    } else {
        o->pz_alvo = o->pz_falta = o->split15 ? MINUTOS(30) : MINUTOS(45);
    }
    o->km_dia = s.km_dia;
    o->ext_disp = br() ? 0 : 2 - s.ext_usadas;
    if (o->ext_disp < 0) o->ext_disp = 0;
    o->red_disp = br() ? 0 : 3 - s.red_usados;
    if (o->red_disp < 0) o->red_disp = 0;
    o->lim_dia = lim_dia();
    o->amp_fim13 = s.inicio + H(13);
    o->amp_fim15 = s.inicio + H(15);
    o->falta_pausa = lim_cont() - s.cond_cont;
    int64_t amp_fim = o->red_disp > 0 ? o->amp_fim15 : o->amp_fim13;
    int32_t p = o->lim_dia - o->usado_dia;
    if (o->falta_pausa < p) p = o->falta_pausa;
    if (s.aberta && amp_fim - s.ultimo_t < p) p = (int32_t)(amp_fim - s.ultimo_t);
    o->pode_conduzir = p < 0 ? 0 : p;
    // semana: desde segunda-feira 00:00 local
    int64_t loc = config_hora_local(s.ultimo_t);
    int64_t seg_local = ((loc / 86400 + 3) / 7) * 7 - 3;   // dia (local) da segunda-feira
    int64_t seg_utc = seg_local * 86400 - (loc - s.ultimo_t);
    o->semana_cond = soma_cond(seg_utc, false) + (s.aberta ? s.cond_dia : 0);
    o->semana_trab = soma_cond(seg_utc, true) + (s.aberta ? s.cond_dia + s.trab_dia : 0);
    o->duas_semanas_cond = soma_cond(seg_utc - 7 * 86400, false) + (s.aberta ? s.cond_dia : 0);
    o->infr_vel = s.infr_vel;
    o->infr_cont = s.infr_cont;
    o->infr_dia = s.infr_dia;
    o->parado = s_parado;
    o->parado_desde = s_parado_desde;
    o->pede_inicio = s_pede_inicio;
    o->pode_reabrir = !s.aberta && s_nhist > 0 && s.fim_anterior > 0;
    xSemaphoreGive(s_mx);
}

void taco_iniciar_jornada(void)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (!s.aberta && s_tem_hora) {
        int64_t agora = s.ultimo_t;
        verificar_semana(agora);
        // descanso diário (9 h ou mais) desde a última jornada: as 4h30 recomeçam
        if (s.fim_anterior == 0 || agora - s.fim_anterior >= (br() ? PAUSA_BR : H(9))) {
            s.cond_cont = 0;
            s.pz_br = 0;
            s.split15 = 0;
        }
        s.aberta = 1;
        s.inicio = agora;
        s.cond_dia = s.trab_dia = s.pausa_dia = 0;
        s.km_dia = 0;
        s.infr_vel = s.infr_cont = s.infr_dia = 0;
        s.avisos = 0;
        s.atividade = s_parado ? TACO_MARTELO : TACO_CONDUCAO;
        s.inicio_ativ = agora;
        s.avisos &= ~AV_PZ_FEITA;
        s_nev = 0;
        ev_add(s.atividade, agora);
        guardar();
        ESP_LOGI(TAG, "jornada iniciada");
    }
    xSemaphoreGive(s_mx);
}

void taco_encerrar_jornada(void)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (s.aberta) {
        int64_t agora = s.ultimo_t;
        fim_segmento(agora);
        taco_dia_t d = {
            .inicio = s.inicio, .fim = agora,
            .cond = s.cond_dia, .trab = s.trab_dia, .pausa = s.pausa_dia,
            .km = s.km_dia, .infr = (uint8_t)(s.infr_vel + s.infr_cont + s.infr_dia),
        };
        if (s_nhist == MAX_HIST) ev_apagar(s_hist[MAX_HIST - 1].inicio);   // a mais antiga sai
        ev_gravar(s.inicio);
        s_nev = 0;
        memmove(&s_hist[1], &s_hist[0], sizeof(taco_dia_t) * (MAX_HIST - 1));
        s_hist[0] = d;
        if (s_nhist < MAX_HIST) s_nhist++;
        if (!br() && s.cond_dia > H(9)) s.ext_usadas++;
        if (!br() && agora - s.inicio > H(13)) s.red_usados++;
        s.aberta = 0;
        s.fim_anterior = agora;
        s.atividade = TACO_DESCANSO;
        s.inicio_ativ = agora;
        guardar();
        ESP_LOGI(TAG, "jornada encerrada");
    }
    xSemaphoreGive(s_mx);
}

void taco_reabrir_jornada(void)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (!s.aberta && s_nhist > 0) {
        taco_dia_t d = s_hist[0];
        int64_t agora = s.ultimo_t;
        if (d.cond > H(9) && s.ext_usadas > 0) s.ext_usadas--;
        if (d.fim - d.inicio > H(13) && s.red_usados > 0) s.red_usados--;
        memmove(&s_hist[0], &s_hist[1], sizeof(taco_dia_t) * (MAX_HIST - 1));
        s_nhist--;
        s.aberta = 1;
        s.inicio = d.inicio;
        s.cond_dia = d.cond;
        s.trab_dia = d.trab;
        // o tempo fechado conta como pausa (o motorista não estava a trabalhar)
        s.pausa_dia = d.pausa + (int32_t)(agora - d.fim);
        s.km_dia = d.km;
        s_nev = ev_ler(d.inicio, s_ev, MAX_EV);
        ev_apagar(d.inicio);
        s.atividade = TACO_PAUSA;
        s.inicio_ativ = d.fim;
        s.fim_anterior = 0;
        if (s.cond_cont > 0) somar_pz_br(agora - d.fim);
        ev_add(TACO_PAUSA, d.fim);
        s.avisos &= ~AV_PZ_FEITA;
        guardar();
        ESP_LOGI(TAG, "jornada reaberta");
    }
    xSemaphoreGive(s_mx);
}

void taco_definir_atividade(taco_ativ_t a)
{
    if (a != TACO_PAUSA && a != TACO_MARTELO && a != TACO_CARGA) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    // sem a hora do GPS (logo a seguir a ligar) "parado desde" ainda não vale nada:
    // era daqui que vinham as pausas de 499240 h
    if (s.aberta && s_parado && s_tem_hora) {
        // a escolha vale desde que parou, se ainda está no martelo automático dessa paragem.
        // Jornada aberta já parado (parou antes do início) ou martelo escolhido à mão:
        // vale a partir do toque. Até à 0.8.15 o toque era ignorado no primeiro caso.
        bool automatico = s.atividade == TACO_MARTELO && s_parado_desde >= s.inicio &&
                          s.inicio_ativ == s_parado_desde && s_parado_desde <= s.ultimo_t;
        if (automatico && a != TACO_MARTELO) {
            int32_t ja = (int32_t)(s.ultimo_t - s_parado_desde);
            s.trab_dia -= ja;
            if (s.trab_dia < 0) s.trab_dia = 0;
            s.atividade = a;
            s.inicio_ativ = s_parado_desde;
            ev_add(a, s_parado_desde);
            if (a == TACO_PAUSA) {
                s.pausa_dia += ja;
                if (s.cond_cont > 0) somar_pz_br(ja);
            } else s.trab_dia += ja;
        } else {
            mudar(a, s.ultimo_t);
        }
        s_falou_parado = true;
        guardar();
    }
    xSemaphoreGive(s_mx);
}

void taco_mudar_fuso(int fuso)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    bool antes = br();
    g_cfg.fuso = fuso;
    if (br() != antes) {
        // o que já foi feito continua a contar; o que já passava do limite novo no momento
        // da troca não vira infração (não havia essa regra enquanto se conduzia)
        s.pz_br = 0;
        if (br() && s.cond_cont > 0) {
            if (s.split15) somar_pz_br(MINUTOS(15));
            if (s.aberta && s.atividade == TACO_PAUSA && !(s.avisos & AV_PZ_FEITA) && s_tem_hora)
                somar_pz_br(s.ultimo_t - s.inicio_ativ);
        }
        s.avisos &= ~(AV_PAUSA15 | AV_PAUSA | AV_DIA | AV_AMP);
        if (s.cond_cont >= lim_cont() - MINUTOS(15)) s.avisos |= AV_PAUSA15;
        if (s.cond_cont >= lim_cont()) s.avisos |= AV_PAUSA;
        if (usado_dia() >= lim_dia()) s.avisos |= AV_DIA;
        guardar();
        ESP_LOGI(TAG, "regras: %s", br() ? "Brasil" : "Europa");
    }
    xSemaphoreGive(s_mx);
}

void taco_infracao_velocidade(void)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (s.aberta) { s.infr_vel++; ev_add(TEV_INFR_VEL, s.ultimo_t); }
    xSemaphoreGive(s_mx);
}

int taco_historico(taco_dia_t *out, int max)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    int n = s_nhist < max ? s_nhist : max;
    memcpy(out, s_hist, sizeof(taco_dia_t) * n);
    xSemaphoreGive(s_mx);
    return n;
}

// ------------------------------------------------------------------ apagar jornada (com desfazer)
static struct {
    bool tem;
    taco_dia_t d;
    taco_evento_t ev[MAX_EV];
    int nev;
    bool tirou_ext, tirou_red;
} s_apagada;

bool taco_apagar_jornada(int64_t inicio)
{
    bool ok = false;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    for (int i = 0; i < s_nhist; i++) {
        if (s_hist[i].inicio != inicio) continue;
        taco_dia_t d = s_hist[i];
        s_apagada.tem = true;
        s_apagada.d = d;
        s_apagada.nev = ev_ler(d.inicio, s_apagada.ev, MAX_EV);
        // se era desta semana, devolve a extensão de 10 h / o descanso reduzido que usou
        bool desta = semana_de(d.inicio) == s.semana;
        s_apagada.tirou_ext = desta && d.cond > H(9) && s.ext_usadas > 0;
        s_apagada.tirou_red = desta && d.fim - d.inicio > H(13) && s.red_usados > 0;
        if (s_apagada.tirou_ext) s.ext_usadas--;
        if (s_apagada.tirou_red) s.red_usados--;
        ev_apagar(d.inicio);
        memmove(&s_hist[i], &s_hist[i + 1], sizeof(taco_dia_t) * (s_nhist - i - 1));
        s_nhist--;
        // a última jornada que se pode reabrir passa a ser a que ficou em primeiro
        if (i == 0 && !s.aberta) s.fim_anterior = s_nhist ? s_hist[0].fim : 0;
        guardar();
        ok = true;
        ESP_LOGI(TAG, "jornada apagada");
        break;
    }
    xSemaphoreGive(s_mx);
    return ok;
}

bool taco_desfazer_apagar(void)
{
    bool ok = false;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (s_apagada.tem) {
        taco_dia_t d = s_apagada.d;
        if (s_nhist == MAX_HIST) { ev_apagar(s_hist[MAX_HIST - 1].inicio); s_nhist--; }
        int i = 0;   // mais recente primeiro
        while (i < s_nhist && s_hist[i].inicio > d.inicio) i++;
        memmove(&s_hist[i + 1], &s_hist[i], sizeof(taco_dia_t) * (s_nhist - i));
        s_hist[i] = d;
        s_nhist++;
        ev_gravar_de(d.inicio, s_apagada.ev, s_apagada.nev);
        if (s_apagada.tirou_ext) s.ext_usadas++;
        if (s_apagada.tirou_red) s.red_usados++;
        if (i == 0 && !s.aberta) s.fim_anterior = d.fim;
        s_apagada.tem = false;
        guardar();
        ok = true;
        ESP_LOGI(TAG, "jornada reposta");
    }
    xSemaphoreGive(s_mx);
    return ok;
}

void taco_esquecer_apagada(void) { s_apagada.tem = false; }

int taco_eventos(int idx, taco_dia_t *dia, taco_evento_t *out, int max)
{
    int n = -1;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (idx < 0) {
        if (s.aberta) {
            taco_dia_t d = {
                .inicio = s.inicio, .fim = s.ultimo_t,
                .cond = s.cond_dia, .trab = s.trab_dia, .pausa = s.pausa_dia,
                .km = s.km_dia, .infr = (uint8_t)(s.infr_vel + s.infr_cont + s.infr_dia),
            };
            *dia = d;
            n = s_nev < max ? s_nev : max;
            memcpy(out, s_ev, sizeof(taco_evento_t) * n);
        }
    } else if (idx < s_nhist) {
        *dia = s_hist[idx];
        n = ev_ler(s_hist[idx].inicio, out, max);
    }
    xSemaphoreGive(s_mx);
    return n;
}
