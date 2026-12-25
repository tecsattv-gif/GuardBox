// GuardBox - telas (LVGL 8.3, paisagem 800x480)
// 1) Abertura: logotipo (escudo com velocímetro), nome, créditos e versão.
// 2) Painel: velocidade grande, arco do velocímetro, satélites, hora e aviso de 90 km/h.
#include "ui.h"

#include <stdio.h>
#include <string.h>
#include <math.h>
#include "lvgl.h"
#include "esp_timer.h"
#include "gps.h"
#include "config.h"
#include "fuso.h"
#include "board_p4.h"
#include "wifi.h"
#include "ota.h"
#include "clima.h"
#include "diag.h"
#include "audio.h"
#include "taco.h"
#include "radar.h"
#include "sdcard.h"
#include "ponte.h"

LV_FONT_DECLARE(gb_font_18);
LV_FONT_DECLARE(gb_font_24);
LV_FONT_DECLARE(gb_font_34);
LV_FONT_DECLARE(gb_font_56);
LV_FONT_DECLARE(gb_font_speed);

#define COR_FUNDO     lv_color_hex(0x0E1114)
#define COR_CARTAO    lv_color_hex(0x1A1F25)
#define COR_TEXTO     lv_color_hex(0xECEFF1)
#define COR_FRACO     lv_color_hex(0x8A949E)
#define COR_DESTAQUE  lv_color_hex(0x2ECC71)   // verde do SpeedGuard
#define COR_AMARELO   lv_color_hex(0xF5C542)
#define COR_VERMELHO  lv_color_hex(0xE5484D)

// brilho automático: segue a altura do sol na posição do GPS.
// Sol acima de +6° = brilho de dia; abaixo de -6° (fim do crepúsculo) = brilho
// da noite; entre os dois passa aos poucos. Sem posição GPS usa 20h–7h.
#define NOITE_INICIO 20
#define NOITE_FIM    7
#define SOL_DIA_GRAUS    6.0
#define SOL_NOITE_GRAUS (-6.0)
static float  s_bri_atual = -1;      // brilho aplicado agora (%), -1 = ainda nenhum
static float  s_bri_alvo  = 100;     // brilho para onde caminha (%)
static bool   s_pos_ok = false;      // já houve posição GPS válida
static double s_pos_lat, s_pos_lon;
static int64_t s_utc = 0;            // última hora UTC do GPS
static int    s_hora_local = 12;
static void aplicar_brilho(void);
static float brilho_automatico(void);
static lv_obj_t *escolha(lv_obj_t *c, const char **mapa, int sel, int w, lv_event_cb_t cb);

#define VEL_MAX_ARCO  130

static const char *s_versao = "";

static void criar_cartoes_painel(lv_obj_t *col);
static void criar_config_extra(lv_obj_t *lista);

// ---------------------------------------------------------------- utilidades
static lv_obj_t *rotulo(lv_obj_t *pai, const lv_font_t *f, lv_color_t cor, const char *txt)
{
    lv_obj_t *l = lv_label_create(pai);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, cor, 0);
    lv_label_set_text(l, txt);
    return l;
}

static lv_obj_t *cartao(lv_obj_t *pai, int x, int y, int w, int h)
{
    lv_obj_t *c = lv_obj_create(pai);
    lv_obj_remove_style_all(c);
    lv_obj_set_pos(c, x, y);
    lv_obj_set_size(c, w, h);
    lv_obj_set_style_bg_color(c, COR_CARTAO, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c, 16, 0);
    lv_obj_set_style_pad_all(c, 14, 0);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    return c;
}

static lv_obj_t *tela_nova(void)
{
    lv_obj_t *t = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(t, COR_FUNDO, 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    lv_obj_clear_flag(t, LV_OBJ_FLAG_SCROLLABLE);
    return t;
}

// ---------------------------------------------------------------- painel
static lv_obj_t *s_painel;
// pausa no velocímetro: parado em pausa, o arco conta a pausa (preenchido em atualizar_circulo)
static bool s_pz_ativo, s_pz_feita;
static int32_t s_pz_seg, s_pz_alvo = 45 * 60;
static lv_obj_t *s_pz_tit, *s_pz_sub;
// descanso diário no velocímetro (jornada fechada e parado): arco até 11 h, corte nas 9 h
static bool s_ds_ativo, s_ds_red, s_ds_br;
static int32_t s_ds_seg;
static int64_t s_ds_fim;
// carga / descarga e martelo no velocímetro: tempo em h:mm, o arco dá uma volta por hora
static bool s_cg_ativo, s_cg_martelo;
static int32_t s_cg_seg;
static int s_circ_modo = 0;                  // 0 velocidade, 1 pausa, 2 descanso, 3 carga, 4 martelo
static lv_obj_t *s_ds_c9, *s_ds_l9, *s_ds_l11;
static void fmt_hora(char *b, size_t n, int64_t utc);
LV_FONT_DECLARE(gb_font_tempo);
static lv_obj_t *s_data, *s_temp;
static lv_obj_t *s_arco, *s_vel, *s_kmh, *s_hora, *s_sats, *s_sats_txt, *s_net, *s_bt;
static lv_obj_t *s_estado, *s_hdop, *s_pos, *s_aviso, *s_aviso_txt, *s_aviso_num;
static lv_obj_t *s_lim_valor;
static int64_t   s_acima_desde = 0;   // quando passou do limite (us), 0 = não está acima

// hora local: UTC + fuso escolhido nas configurações + horário de verão europeu
static int dia_semana(int y, int m, int d)   // 0 = domingo
{
    static const int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) y -= 1;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}

// altura do sol em graus (aprox. NOAA, erro < 1°) para lat/lon e hora UTC
static double sol_altura(double lat, double lon, int64_t utc)
{
    const double rad = M_PI / 180.0;
    double d = (double)utc / 86400.0 - 10957.5;            // dias desde J2000.0
    double g = fmod(357.529 + 0.98560028 * d, 360.0) * rad; // anomalia média
    double q = fmod(280.459 + 0.98564736 * d, 360.0);       // longitude média
    double L = (q + 1.915 * sin(g) + 0.020 * sin(2 * g)) * rad;
    double e = (23.439 - 0.00000036 * d) * rad;
    double ra  = atan2(cos(e) * sin(L), cos(L));
    double dec = asin(sin(e) * sin(L));
    double gmst = fmod(280.46061837 + 360.98564736629 * d, 360.0) * rad;
    double ha = gmst + lon * rad - ra;                      // ângulo horário
    double alt = asin(sin(lat * rad) * sin(dec) + cos(lat * rad) * cos(dec) * cos(ha));
    return alt / rad;
}

// brilho (%) que o ecrã deve ter agora
static float brilho_automatico(void)
{
    if (!g_cfg.noite_auto) return g_cfg.brilho;
    float dia = g_cfg.brilho, noite = g_cfg.brilho_noite;
    if (s_pos_ok && s_utc > 0) {
        double a = sol_altura(s_pos_lat, s_pos_lon, s_utc);
        double t = (a - SOL_NOITE_GRAUS) / (SOL_DIA_GRAUS - SOL_NOITE_GRAUS);
        if (t < 0) t = 0;
        if (t > 1) t = 1;
        return noite + (float)t * (dia - noite);
    }
    bool n = s_hora_local >= NOITE_INICIO || s_hora_local < NOITE_FIM;
    return n ? noite : dia;
}

static void cor_velocidade(lv_color_t c)
{
    lv_obj_set_style_text_color(s_vel, c, 0);
    lv_obj_set_style_arc_color(s_arco, c, LV_PART_INDICATOR);
}

static void atualizar_painel(lv_timer_t *t)
{
    (void)t;
    gps_data_t g;
    gps_get(&g);
    int64_t agora = esp_timer_get_time();
    bool sem_dados = g.last_update_us == 0 || (agora - g.last_update_us) > 3000000;

    // ícone da internet (Wi-Fi da ponte ou do C6), 1 vez por segundo
    static int s_net_tic = 0;
    static int s_net_ant = -1;
    if (s_net && ++s_net_tic >= 10) {
        s_net_tic = 0;
        wifi_estado_t w = wifi_estado();
        int e = (w == WIFI_LIGADO) ? 2 : (w == WIFI_A_LIGAR) ? 1 : 0;
        if (e != s_net_ant) {
            s_net_ant = e;
            lv_obj_set_style_text_color(s_net, e == 2 ? COR_DESTAQUE : e == 1 ? COR_AMARELO : COR_FRACO, 0);
            lv_obj_set_style_opa(s_net, e == 0 ? LV_OPA_40 : LV_OPA_COVER, 0);
        }
        // ícone do tacógrafo
        static int s_bt_ant = -1;
        ponte_info_t pi;
        ponte_info(&pi);
        int b = 0;
        if (ponte_tacho_atividade() >= 0) b = 2;
        else if (pi.presente && (!strcmp(pi.estado, "LIGANDO") || !strcmp(pi.estado, "PIN") ||
                                 !strcmp(pi.estado, "LIGADO"))) b = 1;
        if (s_bt && b != s_bt_ant) {
            s_bt_ant = b;
            if (b == 0) lv_obj_add_flag(s_bt, LV_OBJ_FLAG_HIDDEN);
            else {
                lv_obj_clear_flag(s_bt, LV_OBJ_FLAG_HIDDEN);
                lv_obj_set_style_text_color(s_bt, b == 2 ? COR_DESTAQUE : COR_AMARELO, 0);
            }
        }
    }

    // satélites
    char buf[64];
    snprintf(buf, sizeof buf, "%u", g.sats);
    lv_label_set_text(s_sats, sem_dados ? "–" : buf);

    // estado do GPS
    if (sem_dados) {
        lv_label_set_text(s_estado, "Sem dados – ver o cabo INPUT");
        lv_obj_set_style_text_color(s_estado, COR_VERMELHO, 0);
    } else if (!g.valid) {
        lv_label_set_text(s_estado, "Procurando satélites…");
        lv_obj_set_style_text_color(s_estado, COR_AMARELO, 0);
    } else {
        lv_label_set_text(s_estado, "GPS OK");
        lv_obj_set_style_text_color(s_estado, COR_DESTAQUE, 0);
    }

    // hora
    if (!sem_dados && g.year > 2000) {
        int h = (int)((config_hora_local(gps_utc(&g)) / 3600) % 24);
        snprintf(buf, sizeof buf, "%02d:%02u", h, g.min);
        lv_label_set_text(s_hora, buf);
        s_hora_local = h;
        s_utc = gps_utc(&g);
        // data local (dd/mm/aa) ao lado do relógio
        int64_t dias = config_hora_local(s_utc);
        dias = (dias >= 0 ? dias : dias - 86399) / 86400;
        int64_t z = dias + 719468, era = (z >= 0 ? z : z - 146096) / 146097;
        int64_t doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
        int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
        int dia = (int)(doy - (153 * mp + 2) / 5 + 1), mes = (int)(mp < 10 ? mp + 3 : mp - 9);
        int ano = (int)(yoe + era * 400 + (mes <= 2));
        snprintf(buf, sizeof buf, "%02d/%02d/%02d", dia, mes, ano % 100);
        lv_label_set_text(s_data, buf);
    }
    int graus;
    if (clima_temp(&graus)) snprintf(buf, sizeof buf, "%d°C", graus);
    else buf[0] = 0;
    if (strcmp(buf, lv_label_get_text(s_temp))) lv_label_set_text(s_temp, buf);
    if (g.valid && !sem_dados && (g.lat != 0 || g.lon != 0)) {
        s_pos_ok = true;
        s_pos_lat = g.lat;
        s_pos_lon = g.lon;
    }
    // brilho: caminha devagar para o alvo (~2 % por segundo), sem saltos
    s_bri_alvo = brilho_automatico();
    if (s_bri_atual < 0) aplicar_brilho();
    else if (fabsf(s_bri_alvo - s_bri_atual) >= 0.2f) {
        s_bri_atual += (s_bri_alvo > s_bri_atual) ? 0.2f : -0.2f;
        board_p4_set_brightness((uint8_t)lroundf(s_bri_atual * 255 / 100));
    }

    if (g.valid && !sem_dados) {
        snprintf(buf, sizeof buf, "GPS OK  •  HDOP %.1f", g.hdop);
        lv_label_set_text(s_estado, buf);
    }

    // velocidade
    int v = (g.valid && !sem_dados) ? (int)lroundf(g.speed_kmh) : 0;
    if (v < 2) v = 0;   // parado: ignora o "ruído" do GPS
    bool pz = s_pz_ativo && v == 0;
    bool ds = !pz && s_ds_ativo && v == 0;
    bool cg = !pz && !ds && s_cg_ativo && v == 0;
    int modo = pz ? 1 : ds ? 2 : cg ? (s_cg_martelo ? 4 : 3) : 0;
    if (modo != s_circ_modo) {
        s_circ_modo = modo;
        lv_arc_set_range(s_arco, 0, modo ? 1000 : VEL_MAX_ARCO);
        // texto curto antes de medir: com "11:40" na letra grande o rótulo quebrava em
        // duas linhas e o número ficava alto demais no círculo
        lv_label_set_text(s_vel, "0");
        lv_obj_set_style_text_font(s_vel, modo >= 2 ? &gb_font_tempo : &gb_font_speed, 0);
        lv_obj_align_to(s_vel, s_arco, LV_ALIGN_CENTER, 0, modo >= 2 ? -4 : -12);
        lv_obj_t *circ[] = { s_pz_tit, s_pz_sub };
        for (int i = 0; i < 2; i++) {
            if (modo) lv_obj_clear_flag(circ[i], LV_OBJ_FLAG_HIDDEN);
            else lv_obj_add_flag(circ[i], LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_t *cortes[] = { s_ds_c9, s_ds_l9, s_ds_l11 };
        for (int i = 0; i < 3; i++) {
            if (modo == 2 && (i == 2 || !fuso_brasil(g_cfg.fuso))) lv_obj_clear_flag(cortes[i], LV_OBJ_FLAG_HIDDEN);
            else lv_obj_add_flag(cortes[i], LV_OBJ_FLAG_HIDDEN);
        }
        lv_label_set_text(s_pz_tit, modo == 4 ? "MARTELO" : modo == 3 ? "CARGA" : modo == 2 ? "DESCANSO" : "PAUSA");
        // na pausa, no descanso, na carga e no martelo o número não é velocidade: o "km/h" sai
        if (modo) lv_obj_add_flag(s_kmh, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_clear_flag(s_kmh, LV_OBJ_FLAG_HIDDEN);
    }
    lv_color_t cor_pz = s_pz_feita ? COR_DESTAQUE : lv_color_hex(0x4FA3F7);
    if (ds) {
        int32_t seg = s_ds_seg < 0 ? 0 : s_ds_seg;
        cor_pz = seg >= 11 * 3600 || (seg >= 9 * 3600 && s_ds_red) ? COR_DESTAQUE : lv_color_hex(0x4FA3F7);
        snprintf(buf, sizeof buf, "%ld:%02ld", (long)(seg / 3600), (long)((seg % 3600) / 60));
        lv_label_set_text(s_vel, buf);
        int32_t x = (int32_t)((int64_t)seg * 1000 / (11 * 3600));
        lv_arc_set_value(s_arco, x > 1000 ? 1000 : x);
        char h9[8], h11[8];
        fmt_hora(h9, sizeof h9, s_ds_fim + 9 * 3600);
        fmt_hora(h11, sizeof h11, s_ds_fim + 11 * 3600);
        if (seg >= 11 * 3600) snprintf(buf, sizeof buf, "11h feitas");
        else if (s_ds_br) snprintf(buf, sizeof buf, "11h às %s", h11);
        else if (seg >= 9 * 3600) snprintf(buf, sizeof buf, "9h feitas • 11h %s", h11);
        else snprintf(buf, sizeof buf, "9h %s • 11h %s", h9, h11);
        lv_label_set_text(s_pz_sub, buf);
        lv_obj_set_style_text_color(s_pz_tit, cor_pz, 0);
    } else if (pz) {
        // número grande = minutos de pausa; o arco enche até aos 45 (ou 30)
        int32_t seg = s_pz_seg < 0 ? 0 : s_pz_seg;
        snprintf(buf, sizeof buf, "%ld", (long)(seg / 60));
        lv_label_set_text(s_vel, buf);
        int32_t x = s_pz_feita ? 1000 : (int32_t)((int64_t)seg * 1000 / s_pz_alvo);
        lv_arc_set_value(s_arco, x > 1000 ? 1000 : x);
        if (s_pz_feita) lv_label_set_text(s_pz_sub, "pausa feita");
        else {
            int32_t f = (s_pz_alvo - seg + 59) / 60;   // arredonda para cima
            snprintf(buf, sizeof buf, "faltam %ld min", (long)(f < 1 ? 1 : f));
            lv_label_set_text(s_pz_sub, buf);
        }
        lv_obj_set_style_text_color(s_pz_tit, cor_pz, 0);
    } else if (cg) {
        // carga / descarga e martelo: conta o tempo; não há alvo, por isso o arco dá uma volta por hora
        int32_t seg = s_cg_seg < 0 ? 0 : s_cg_seg;
        cor_pz = COR_AMARELO;
        snprintf(buf, sizeof buf, "%ld:%02ld", (long)(seg / 3600), (long)((seg % 3600) / 60));
        lv_label_set_text(s_vel, buf);
        lv_arc_set_value(s_arco, (int32_t)((int64_t)(seg % 3600) * 1000 / 3600));
        lv_label_set_text(s_pz_sub, "não é pausa");
        lv_obj_set_style_text_color(s_pz_tit, cor_pz, 0);
    } else if (g.valid && !sem_dados) {
        snprintf(buf, sizeof buf, "%d", v);
        lv_label_set_text(s_vel, buf);
        lv_arc_set_value(s_arco, v > VEL_MAX_ARCO ? VEL_MAX_ARCO : v);
    } else {
        lv_label_set_text(s_vel, "--");
        lv_arc_set_value(s_arco, 0);
    }

    // aviso de velocidade excedida: contagem acima do limite, com som
    static int s_ult_som = 99999;
    if (v > g_cfg.limite_kmh) {
        if (s_acima_desde == 0) {
            s_acima_desde = agora;
            s_ult_som = 99999;
            audio_falar1("atencao_velocidade");   // bipe/voz no início da contagem
        }
        int passados = (int)((agora - s_acima_desde) / 1000000);
        int resta = g_cfg.contagem_s - passados;
        if (resta != s_ult_som) {
            if (resta == 20 && g_cfg.contagem_s > 20) audio_falar1("faltam_20_segundos");
            else if (resta < 20 && resta > 0 && resta % 2 == 0) audio_bip();   // bipe intermitente nos últimos 20 s
            else if (resta == 0) { audio_falar1("tempo_excedido"); taco_infracao_velocidade(); }
            else if (resta < 0 && (-resta) % 3 == 0) audio_bip();
            s_ult_som = resta;
        }
        cor_velocidade(COR_VERMELHO);
        if (lv_obj_has_flag(s_aviso, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_clear_flag(s_aviso, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_style_translate_y(s_vel, -24, 0);   // o número sobe para a faixa não o tapar
        }
        if (resta > 0) {
            snprintf(buf, sizeof buf, "Acima de %d km/h", g_cfg.limite_kmh);
            char nb[16];
            snprintf(nb, sizeof nb, "%d:%02d", resta / 60, resta % 60);
            lv_obj_set_style_text_font(s_aviso_num, &gb_font_56, 0);
            lv_label_set_text(s_aviso_num, nb);
            // últimos 20 segundos: o aviso pisca
            bool pisca = resta <= 20 && ((agora / 500000) % 2);
            lv_obj_set_style_bg_opa(s_aviso, pisca ? LV_OPA_40 : LV_OPA_COVER, 0);
        } else {
            snprintf(buf, sizeof buf, "Velocidade excedida");
            lv_obj_set_style_text_font(s_aviso_num, &gb_font_34, 0);
            lv_label_set_text(s_aviso_num, "Tempo excedido");
            lv_obj_set_style_bg_opa(s_aviso, LV_OPA_COVER, 0);
        }
        lv_label_set_text(s_aviso_txt, buf);
    } else {
        s_acima_desde = 0;
        if (!lv_obj_has_flag(s_aviso, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_add_flag(s_aviso, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_style_translate_y(s_vel, 0, 0);
        }
        cor_velocidade(modo ? cor_pz : v >= g_cfg.limite_kmh - 3 ? COR_AMARELO : COR_DESTAQUE);
    }
}

static lv_obj_t *info(lv_obj_t *pai, int y, const char *titulo, lv_obj_t **valor, const lv_font_t *f)
{
    lv_obj_t *c = cartao(pai, 0, y, 270, f == &gb_font_34 ? 92 : 104);
    lv_obj_t *t = rotulo(c, &gb_font_18, COR_FRACO, titulo);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);
    *valor = rotulo(c, f, COR_TEXTO, "–");
    lv_obj_align(*valor, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    return c;
}


// ---------------------------------------------------------------- configurações
static lv_obj_t *s_config, *s_wifi_tela, *s_senha_tela;
static lv_obj_t *s_cfg_lim, *s_cfg_cont, *s_cfg_bri, *s_cfg_wifi, *s_cfg_ota, *s_cfg_temp;
static lv_obj_t *s_wf_estado, *s_wf_diag, *s_wf_lista, *s_senha_tit, *s_senha_ta;
static char s_rede_escolhida[33];

static void aplicar_brilho(void)
{
    // aplica já, sem transição (arranque e mudanças nas Configurações)
    s_bri_alvo = brilho_automatico();
    s_bri_atual = s_bri_alvo;
    board_p4_set_brightness((uint8_t)lroundf(s_bri_atual * 255 / 100));
}

static void atualizar_lim(void)
{
    char b[24];
    snprintf(b, sizeof b, "%d km/h", g_cfg.limite_kmh);
    lv_label_set_text(s_cfg_lim, b);
    if (s_lim_valor) lv_label_set_text(s_lim_valor, b);
}

static void atualizar_cont(void)
{
    char b[24];
    if (g_cfg.contagem_s % 60 == 0) snprintf(b, sizeof b, "%d min", g_cfg.contagem_s / 60);
    else if (g_cfg.contagem_s > 60) snprintf(b, sizeof b, "%d:%02d min", g_cfg.contagem_s / 60, g_cfg.contagem_s % 60);
    else snprintf(b, sizeof b, "%d s", g_cfg.contagem_s);
    lv_label_set_text(s_cfg_cont, b);
}

static void lim_menos(lv_event_t *e) { (void)e; if (g_cfg.limite_kmh > 60) g_cfg.limite_kmh--; atualizar_lim(); config_guardar(); }
static void lim_mais(lv_event_t *e)  { (void)e; if (g_cfg.limite_kmh < 130) g_cfg.limite_kmh++; atualizar_lim(); config_guardar(); }
static void cont_menos(lv_event_t *e) { (void)e; if (g_cfg.contagem_s > 10) g_cfg.contagem_s -= (g_cfg.contagem_s > 60 ? 15 : 5); atualizar_cont(); config_guardar(); }
static void cont_mais(lv_event_t *e)  { (void)e; if (g_cfg.contagem_s < 300) g_cfg.contagem_s += (g_cfg.contagem_s >= 60 ? 15 : 5); atualizar_cont(); config_guardar(); }

static void bri_muda(lv_event_t *e)
{
    lv_obj_t *sl = lv_event_get_target(e);
    g_cfg.brilho = lv_slider_get_value(sl);
    char b[8];
    snprintf(b, sizeof b, "%d%%", g_cfg.brilho);
    lv_label_set_text(s_cfg_bri, b);
    // enquanto arrasta, mostra este brilho; ao largar, volta ao brilho da hora (dia/noite)
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) { aplicar_brilho(); config_guardar(); }
    else board_p4_set_brightness((uint8_t)(g_cfg.brilho * 255 / 100));
}

static lv_obj_t *s_cfg_bri_n;
static void bri_noite_muda(lv_event_t *e)
{
    lv_obj_t *sl = lv_event_get_target(e);
    g_cfg.brilho_noite = lv_slider_get_value(sl);
    char b[8];
    snprintf(b, sizeof b, "%d%%", g_cfg.brilho_noite);
    lv_label_set_text(s_cfg_bri_n, b);
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) { aplicar_brilho(); config_guardar(); }
    else board_p4_set_brightness((uint8_t)(g_cfg.brilho_noite * 255 / 100));
}

static void noite_cb(lv_event_t *e)
{
    uint16_t id = lv_btnmatrix_get_selected_btn(lv_event_get_target(e));
    if (id > 1) return;
    g_cfg.noite_auto = id == 0;
    aplicar_brilho();
    config_guardar();
}

typedef void (*acao_t)(void);
static void confirmar(const char *titulo, const char *texto, acao_t acao);
static lv_obj_t *s_fuso_bm;
static int s_fuso_novo;   // botão: 0 = automático, 1.. = fuso + 1
static int fuso_botao(void) { return g_cfg.fuso_auto || g_cfg.fuso > FUSO_BRASIL ? 0 : g_cfg.fuso + 1; }

static void fuso_aplicar(int bot)
{
    g_cfg.fuso_auto = bot == 0;
    if (bot > 0) taco_mudar_fuso(bot - 1);
    else {
        if (fuso_brasil(g_cfg.fuso)) taco_mudar_fuso(1);   // até haver GPS
        fuso_auto_reiniciar();
    }
    config_guardar();
}

// segue o país pelo GPS (chamado de 2 em 2 vezes por segundo, faz as contas de 5 em 5 s)
static void fuso_automatico(void)
{
    static int64_t ult = 0;
    int64_t us = esp_timer_get_time();
    if (!g_cfg.fuso_auto || us - ult < 5000000) return;
    gps_data_t g;
    gps_get(&g);
    if (!g.valid || us - g.last_update_us > 3000000 || (g.lat == 0 && g.lon == 0)) return;
    ult = us;
    int f = fuso_auto_passo(g_cfg.fuso, g.lat, g.lon, us / 1000000);
    if (f < 0) return;
    taco_mudar_fuso(f);
    config_guardar();
}

static void fuso_sim(void)
{
    fuso_aplicar(s_fuso_novo);
    lv_btnmatrix_set_btn_ctrl(s_fuso_bm, s_fuso_novo, LV_BTNMATRIX_CTRL_CHECKED);
    s_circ_modo = -1;   // o círculo do descanso muda (o Brasil não tem o corte das 9 h)
}

static void fuso_muda(lv_event_t *e)
{
    lv_obj_t *bm = lv_event_get_target(e);
    uint16_t id = lv_btnmatrix_get_selected_btn(bm);
    if (id > 4 || id == fuso_botao()) return;
    bool para_br = id > 0 && fuso_brasil(id - 1);
    if (para_br != fuso_brasil(g_cfg.fuso)) {
        // muda também as regras: só depois de confirmar (até lá fica marcado o atual)
        lv_btnmatrix_set_btn_ctrl(bm, fuso_botao(), LV_BTNMATRIX_CTRL_CHECKED);
        s_fuso_bm = bm;
        s_fuso_novo = id;
        confirmar(para_br ? "Regras do Brasil" : "Regras da Europa",
                  para_br ? "Mudar a hora e as regras para o Brasil?\n5h30 de direção, pausa de 30 min,\njornada 8 h + 2 h, descanso de 11 h."
                                  : "Mudar a hora e as regras para a Europa?\n4h30 de condução, pausa de 45 min,\n9 h ou 10 h por dia.", fuso_sim);
        return;
    }
    fuso_aplicar(id);
}

static void ir_para(lv_obj_t *tela, bool frente)
{
    lv_scr_load_anim(tela, frente ? LV_SCR_LOAD_ANIM_MOVE_LEFT : LV_SCR_LOAD_ANIM_MOVE_RIGHT, 250, 0, false);
}

static void voltar_painel(lv_event_t *e) { (void)e; ir_para(s_painel, false); }
static void voltar_config(lv_event_t *e) { (void)e; ir_para(s_config, false); }
static void voltar_wifi(lv_event_t *e)   { (void)e; ir_para(s_wifi_tela, false); }
static void abrir_config(lv_event_t *e)  { (void)e; ir_para(s_config, true); }

static lv_obj_t *botao(lv_obj_t *pai, const lv_font_t *f, const char *txt, int w, int h, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_btn_create(pai);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x2A323B), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, COR_DESTAQUE, LV_STATE_PRESSED);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_set_ext_click_area(b, 8);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = rotulo(b, f, COR_TEXTO, txt);
    lv_obj_center(l);
    return b;
}

static lv_obj_t *botao_voltar(lv_obj_t *tela, lv_event_cb_t cb)
{
    lv_obj_t *v = botao(tela, &gb_font_24, "", 150, 52, cb);
    lv_obj_set_style_bg_color(v, COR_CARTAO, 0);
    lv_obj_align(v, LV_ALIGN_TOP_LEFT, 16, 10);
    lv_obj_t *l = lv_obj_get_child(v, 0);
    lv_label_set_text(l, "Voltar");
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 44, 0);
    lv_obj_t *vs = rotulo(v, &lv_font_montserrat_20, COR_TEXTO, LV_SYMBOL_LEFT);
    lv_obj_align(vs, LV_ALIGN_LEFT_MID, 14, 0);
    return v;
}

// linha do menu: título, descrição (opcional) e um espaço à direita para os controlos
static lv_obj_t *linha(lv_obj_t *lista, int h, const char *titulo, const char *desc)
{
    lv_obj_t *c = cartao(lista, 0, 0, 760, h);
    lv_obj_t *t = rotulo(c, &gb_font_24, COR_TEXTO, titulo);
    lv_obj_align(t, LV_ALIGN_LEFT_MID, 0, desc ? -14 : 0);
    if (desc) {
        lv_obj_t *d = rotulo(c, &gb_font_18, COR_FRACO, desc);
        lv_obj_align(d, LV_ALIGN_LEFT_MID, 0, 18);
    }
    return c;
}

// controlo  [−]  valor  [+]
static lv_obj_t *menos_mais(lv_obj_t *c, lv_event_cb_t menos, lv_event_cb_t mais)
{
    lv_obj_t *bp = botao(c, &lv_font_montserrat_20, LV_SYMBOL_PLUS, 72, 60, mais);
    lv_obj_align(bp, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_t *v = rotulo(c, &gb_font_34, COR_DESTAQUE, "");
    lv_obj_set_width(v, 160);
    lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(v, LV_ALIGN_RIGHT_MID, -80, 0);
    lv_obj_t *bm = botao(c, &lv_font_montserrat_20, LV_SYMBOL_MINUS, 72, 60, menos);
    lv_obj_align(bm, LV_ALIGN_RIGHT_MID, -248, 0);
    return v;
}

// ---- Wi-Fi: lista de redes e palavra-passe
static void wifi_ver_lista(lv_event_t *e);

static void senha_ok(lv_event_t *e)
{
    (void)e;
    wifi_ligar(s_rede_escolhida, lv_textarea_get_text(s_senha_ta));
    ir_para(s_wifi_tela, false);
}

static void senha_ver(lv_event_t *e)
{
    (void)e;
    lv_textarea_set_password_mode(s_senha_ta, !lv_textarea_get_password_mode(s_senha_ta));
}

static void escolher_rede(lv_event_t *e)
{
    lv_obj_t *b = lv_event_get_target(e);
    const wifi_rede_t *r = lv_event_get_user_data(e);
    (void)b;
    strncpy(s_rede_escolhida, r->ssid, sizeof s_rede_escolhida - 1);
    if (!r->protegida) {
        wifi_ligar(s_rede_escolhida, "");
        return;
    }
    char t[64];
    snprintf(t, sizeof t, "Palavra-passe de \"%s\"", s_rede_escolhida);
    lv_label_set_text(s_senha_tit, t);
    lv_textarea_set_text(s_senha_ta, "");
    lv_textarea_set_password_mode(s_senha_ta, true);
    ir_para(s_senha_tela, true);
}

static wifi_rede_t s_redes_ui[WIFI_MAX_REDES];
static bool s_lista_pendente = false;

static void encher_lista(void)
{
    lv_obj_clean(s_wf_lista);
    int n = wifi_resultados(s_redes_ui, WIFI_MAX_REDES);
    if (n == 0) {
        lv_obj_t *l = rotulo(s_wf_lista, &gb_font_24, COR_FRACO, "Nenhuma rede encontrada");
        (void)l;
        return;
    }
    for (int i = 0; i < n; i++) {
        lv_obj_t *b = botao(s_wf_lista, &gb_font_24, s_redes_ui[i].ssid, 740, 62, escolher_rede);
        lv_obj_set_style_bg_color(b, COR_CARTAO, 0);
        lv_obj_t *l = lv_obj_get_child(b, 0);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 18, 0);
        lv_obj_remove_event_cb(b, escolher_rede);
        lv_obj_add_event_cb(b, escolher_rede, LV_EVENT_CLICKED, &s_redes_ui[i]);
        char info[24];
        int barras = s_redes_ui[i].rssi > -55 ? 4 : s_redes_ui[i].rssi > -67 ? 3 : s_redes_ui[i].rssi > -78 ? 2 : 1;
        snprintf(info, sizeof info, "%s%s", s_redes_ui[i].protegida ? "" : "aberta  ",
                 barras == 4 ? "||||" : barras == 3 ? "|||" : barras == 2 ? "||" : "|");
        lv_obj_t *s = rotulo(b, &gb_font_24, COR_DESTAQUE, info);
        lv_obj_align(s, LV_ALIGN_RIGHT_MID, -18, 0);
    }
}

static void wifi_procurar_cb(lv_event_t *e)
{
    (void)e;
    lv_obj_clean(s_wf_lista);
    if (wifi_procurar()) {
        s_lista_pendente = true;
        rotulo(s_wf_lista, &gb_font_24, COR_FRACO, "A procurar redes…");
    } else {
        rotulo(s_wf_lista, &gb_font_24, COR_FRACO, "O chip Wi-Fi ainda não está pronto");
    }
}

static void wifi_esquecer_cb(lv_event_t *e) { (void)e; wifi_esquecer(); }

static void wifi_ver_lista(lv_event_t *e)
{
    (void)e;
    ir_para(s_wifi_tela, true);
    wifi_procurar_cb(NULL);
}

static void ota_verificar_cb(lv_event_t *e) { (void)e; ota_verificar_agora(); }

static void criar_wifi(void)
{
    s_wifi_tela = tela_nova();
    botao_voltar(s_wifi_tela, voltar_config);
    lv_obj_t *tit = rotulo(s_wifi_tela, &gb_font_34, COR_TEXTO, "Wi-Fi");
    lv_obj_align(tit, LV_ALIGN_TOP_MID, 0, 14);
    lv_obj_t *pr = botao(s_wifi_tela, &gb_font_24, "Procurar", 150, 52, wifi_procurar_cb);
    lv_obj_align(pr, LV_ALIGN_TOP_RIGHT, -16, 10);
    lv_obj_t *esq = botao(s_wifi_tela, &gb_font_18, "Esquecer", 110, 52, wifi_esquecer_cb);
    lv_obj_align(esq, LV_ALIGN_TOP_RIGHT, -176, 10);

    s_wf_estado = rotulo(s_wifi_tela, &gb_font_18, COR_FRACO, "");
    lv_obj_align(s_wf_estado, LV_ALIGN_TOP_LEFT, 20, 74);
    s_wf_diag = rotulo(s_wifi_tela, &gb_font_18, COR_AMARELO, "");
    lv_obj_align(s_wf_diag, LV_ALIGN_TOP_LEFT, 20, 98);

    s_wf_lista = lv_obj_create(s_wifi_tela);
    lv_obj_remove_style_all(s_wf_lista);
    lv_obj_set_size(s_wf_lista, 768, 346);
    lv_obj_align(s_wf_lista, LV_ALIGN_BOTTOM_MID, 0, -6);
    lv_obj_set_flex_flow(s_wf_lista, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_wf_lista, 8, 0);
    lv_obj_set_style_pad_left(s_wf_lista, 14, 0);
    lv_obj_set_scroll_dir(s_wf_lista, LV_DIR_VER);

    // tela da palavra-passe (teclado no ecrã)
    s_senha_tela = tela_nova();
    botao_voltar(s_senha_tela, voltar_wifi);
    s_senha_tit = rotulo(s_senha_tela, &gb_font_24, COR_TEXTO, "");
    lv_obj_align(s_senha_tit, LV_ALIGN_TOP_LEFT, 186, 22);
    s_senha_ta = lv_textarea_create(s_senha_tela);
    lv_textarea_set_one_line(s_senha_ta, true);
    lv_textarea_set_password_mode(s_senha_ta, true);
    lv_textarea_set_max_length(s_senha_ta, 63);
    lv_obj_set_size(s_senha_ta, 560, 56);
    lv_obj_align(s_senha_ta, LV_ALIGN_TOP_LEFT, 16, 76);
    lv_obj_set_style_text_font(s_senha_ta, &gb_font_24, 0);
    lv_obj_set_style_bg_color(s_senha_ta, COR_CARTAO, 0);
    lv_obj_set_style_text_color(s_senha_ta, COR_TEXTO, 0);
    lv_obj_set_style_border_color(s_senha_ta, COR_DESTAQUE, 0);
    lv_obj_t *ver = botao(s_senha_tela, &gb_font_18, "Mostrar", 90, 56, senha_ver);
    lv_obj_align(ver, LV_ALIGN_TOP_LEFT, 586, 76);
    lv_obj_t *ok = botao(s_senha_tela, &gb_font_24, "Ligar", 92, 56, senha_ok);
    lv_obj_set_style_bg_color(ok, COR_DESTAQUE, 0);
    lv_obj_align(ok, LV_ALIGN_TOP_RIGHT, -16, 76);
    lv_obj_t *kb = lv_keyboard_create(s_senha_tela);
    lv_obj_set_size(kb, 800, 330);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_text_font(kb, &lv_font_montserrat_20, 0);
    lv_keyboard_set_textarea(kb, s_senha_ta);
    lv_obj_add_event_cb(kb, senha_ok, LV_EVENT_READY, NULL);
}

static void criar_config(void)
{
    s_config = tela_nova();
    botao_voltar(s_config, voltar_painel);
    lv_obj_t *tit = rotulo(s_config, &gb_font_34, COR_TEXTO, "Configurações");
    lv_obj_align(tit, LV_ALIGN_TOP_MID, 60, 14);

    // lista que rola para cima e para baixo
    lv_obj_t *lista = lv_obj_create(s_config);
    lv_obj_remove_style_all(lista);
    lv_obj_set_size(lista, 784, 408);
    lv_obj_align(lista, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_flex_flow(lista, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(lista, 10, 0);
    lv_obj_set_style_pad_left(lista, 12, 0);
    lv_obj_set_style_pad_bottom(lista, 44, 0);   // o fundo do ecrã fica escondido pela moldura
    lv_obj_set_scroll_dir(lista, LV_DIR_VER);

    // 1) limite
    lv_obj_t *c1 = linha(lista, 92, "Limite do caminhão", "Aviso acima deste valor");
    s_cfg_lim = menos_mais(c1, lim_menos, lim_mais);
    atualizar_lim();

    // 2) contagem
    lv_obj_t *c2 = linha(lista, 92, "Contagem do aviso", "Tempo para voltar abaixo do limite");
    s_cfg_cont = menos_mais(c2, cont_menos, cont_mais);
    atualizar_cont();

    // 3) brilho
    lv_obj_t *c3 = linha(lista, 80, "Brilho da tela", NULL);
    lv_obj_t *sl = lv_slider_create(c3);
    lv_obj_set_size(sl, 330, 20);
    lv_obj_align(sl, LV_ALIGN_RIGHT_MID, -100, 0);
    lv_slider_set_range(sl, 10, 100);
    lv_slider_set_value(sl, g_cfg.brilho, LV_ANIM_OFF);
    lv_obj_set_ext_click_area(sl, 24);
    lv_obj_set_style_bg_color(sl, lv_color_hex(0x2A323B), LV_PART_MAIN);
    lv_obj_set_style_bg_color(sl, COR_DESTAQUE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(sl, COR_TEXTO, LV_PART_KNOB);
    lv_obj_set_style_pad_all(sl, 8, LV_PART_KNOB);
    lv_obj_add_event_cb(sl, bri_muda, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(sl, bri_muda, LV_EVENT_RELEASED, NULL);
    s_cfg_bri = rotulo(c3, &gb_font_24, COR_DESTAQUE, "");
    lv_obj_align(s_cfg_bri, LV_ALIGN_RIGHT_MID, 0, 0);
    char b[8];
    snprintf(b, sizeof b, "%d%%", g_cfg.brilho);
    lv_label_set_text(s_cfg_bri, b);

    // 3b) modo noturno
    static const char *nt[] = {"Auto", "Desligado", ""};
    lv_obj_t *cn = linha(lista, 92, "Brilho automático", "Segue o pôr e o nascer do sol");
    escolha(cn, nt, g_cfg.noite_auto ? 0 : 1, 300, noite_cb);

    lv_obj_t *cb = linha(lista, 80, "Brilho à noite", NULL);
    lv_obj_t *sn = lv_slider_create(cb);
    lv_obj_set_size(sn, 330, 20);
    lv_obj_align(sn, LV_ALIGN_RIGHT_MID, -100, 0);
    lv_slider_set_range(sn, 5, 100);
    lv_slider_set_value(sn, g_cfg.brilho_noite, LV_ANIM_OFF);
    lv_obj_set_ext_click_area(sn, 24);
    lv_obj_set_style_bg_color(sn, lv_color_hex(0x2A323B), LV_PART_MAIN);
    lv_obj_set_style_bg_color(sn, COR_DESTAQUE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(sn, COR_TEXTO, LV_PART_KNOB);
    lv_obj_set_style_pad_all(sn, 8, LV_PART_KNOB);
    lv_obj_add_event_cb(sn, bri_noite_muda, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(sn, bri_noite_muda, LV_EVENT_RELEASED, NULL);
    s_cfg_bri_n = rotulo(cb, &gb_font_24, COR_DESTAQUE, "");
    lv_obj_align(s_cfg_bri_n, LV_ALIGN_RIGHT_MID, 0, 0);
    snprintf(b, sizeof b, "%d%%", g_cfg.brilho_noite);
    lv_label_set_text(s_cfg_bri_n, b);

    // 4) fuso
    lv_obj_t *c4 = linha(lista, 226, "Fuso horário", NULL);
    lv_obj_t *t4 = lv_obj_get_child(c4, 0);
    lv_obj_align(t4, LV_ALIGN_TOP_LEFT, 0, 0);
    static const char *fusos[] = {"Automático (GPS)", "\n", "Portugal / UK", "Europa Central", "\n", "Europa Leste", "Brasil", ""};
    lv_obj_t *bm = lv_btnmatrix_create(c4);
    lv_btnmatrix_set_map(bm, fusos);
    lv_btnmatrix_set_btn_ctrl_all(bm, LV_BTNMATRIX_CTRL_CHECKABLE);
    lv_btnmatrix_set_one_checked(bm, true);
    lv_btnmatrix_set_btn_ctrl(bm, fuso_botao(), LV_BTNMATRIX_CTRL_CHECKED);
    lv_obj_set_size(bm, 470, 190);
    lv_obj_align(bm, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_style_bg_opa(bm, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(bm, 0, 0);
    lv_obj_set_style_pad_all(bm, 0, 0);
    lv_obj_set_style_pad_gap(bm, 8, 0);
    lv_obj_set_style_text_font(bm, &gb_font_18, LV_PART_ITEMS);
    lv_obj_set_style_text_color(bm, COR_TEXTO, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(bm, lv_color_hex(0x2A323B), LV_PART_ITEMS);
    lv_obj_set_style_bg_color(bm, COR_DESTAQUE, LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_text_color(bm, lv_color_hex(0x0E1114), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_radius(bm, 12, LV_PART_ITEMS);
    lv_obj_set_style_border_width(bm, 0, LV_PART_ITEMS);
    lv_obj_add_event_cb(bm, fuso_muda, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_t *d4 = rotulo(c4, &gb_font_18, COR_FRACO, "Automático: muda ao\npassar de país, com o\nhorário de verão.\nBrasil: muda também as\nregras de direção e\ndescanso");
    lv_obj_align(d4, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    // 5) Wi-Fi
    lv_obj_t *c5 = linha(lista, 92, "Wi-Fi", " ");
    s_cfg_wifi = lv_obj_get_child(c5, 1);
    lv_obj_t *bw = botao(c5, &gb_font_24, "Redes", 150, 60, wifi_ver_lista);
    lv_obj_align(bw, LV_ALIGN_RIGHT_MID, 0, 0);

    lv_obj_t *ct = linha(lista, 92, "Temperatura no local", " ");
    s_cfg_temp = lv_obj_get_child(ct, 1);

    // 6) atualizações
    lv_obj_t *c6 = linha(lista, 92, "Atualização automática", " ");
    s_cfg_ota = lv_obj_get_child(c6, 1);
    lv_obj_t *bo = botao(c6, &gb_font_24, "Procurar", 150, 60, ota_verificar_cb);
    lv_obj_align(bo, LV_ALIGN_RIGHT_MID, 0, 0);

    criar_config_extra(lista);

    // reinícios inesperados: o que o diag.c guardou
    char rn[420], rt[48];
    int nr = diag_texto(rn, sizeof rn);
    if (nr) {
        snprintf(rt, sizeof rt, "Reinícios inesperados: %d", nr);
        lv_obj_t *cr = cartao(lista, 0, 0, 760, 176);
        lv_obj_t *r1 = rotulo(cr, &gb_font_24, COR_TEXTO, rt);
        lv_obj_align(r1, LV_ALIGN_TOP_LEFT, 0, 0);
        lv_obj_t *r2 = rotulo(cr, &gb_font_18, COR_FRACO, rn);
        lv_obj_set_width(r2, 720);
        lv_label_set_long_mode(r2, LV_LABEL_LONG_CLIP);
        lv_obj_align(r2, LV_ALIGN_TOP_LEFT, 0, 34);
    }

    // sobre
    char sobre[96];
    snprintf(sobre, sizeof sobre, "GuardBox %s  •  Luiz Alberto Cardoso  •  Tempo: Open-Meteo.com", s_versao);
    lv_obj_t *so = rotulo(lista, &gb_font_18, COR_FRACO, sobre);
    (void)so;

    criar_wifi();
}

// ---------------------------------------------------------------- avisos de atualização
static lv_obj_t *s_ota_caixa, *s_ota_txt, *s_ota_barra, *s_ota_sim, *s_ota_nao;
static void mostrar(lv_obj_t *o, bool v);

static void ota_sim(lv_event_t *e) { (void)e; ota_aceitar(); }
static void ota_nao(lv_event_t *e) { (void)e; ota_recusar(); lv_obj_add_flag(s_ota_caixa, LV_OBJ_FLAG_HIDDEN); }

static void criar_caixa_ota(void)
{
    s_ota_caixa = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_ota_caixa);
    lv_obj_set_size(s_ota_caixa, 560, 250);
    lv_obj_align(s_ota_caixa, LV_ALIGN_TOP_MID, 0, 58);   // acima do cartão "Camião parado", para não ficar tapada
    lv_obj_set_style_bg_color(s_ota_caixa, COR_CARTAO, 0);
    lv_obj_set_style_bg_opa(s_ota_caixa, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_ota_caixa, COR_DESTAQUE, 0);
    lv_obj_set_style_border_width(s_ota_caixa, 3, 0);
    lv_obj_set_style_radius(s_ota_caixa, 18, 0);
    lv_obj_set_style_pad_all(s_ota_caixa, 20, 0);
    lv_obj_clear_flag(s_ota_caixa, LV_OBJ_FLAG_SCROLLABLE);
    s_ota_txt = rotulo(s_ota_caixa, &gb_font_24, COR_TEXTO, "");
    lv_obj_set_width(s_ota_txt, 510);
    lv_obj_set_style_text_align(s_ota_txt, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_ota_txt, LV_LABEL_LONG_WRAP);
    lv_obj_align(s_ota_txt, LV_ALIGN_TOP_MID, 0, 6);
    s_ota_barra = lv_bar_create(s_ota_caixa);
    lv_obj_set_size(s_ota_barra, 480, 22);
    lv_obj_align(s_ota_barra, LV_ALIGN_BOTTOM_MID, 0, -20);
    lv_bar_set_range(s_ota_barra, 0, 100);
    lv_obj_set_style_bg_color(s_ota_barra, lv_color_hex(0x2A323B), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_ota_barra, COR_DESTAQUE, LV_PART_INDICATOR);
    s_ota_sim = botao(s_ota_caixa, &gb_font_24, "Atualizar", 220, 64, ota_sim);
    lv_obj_set_style_bg_color(s_ota_sim, COR_DESTAQUE, 0);
    lv_obj_align(s_ota_sim, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    s_ota_nao = botao(s_ota_caixa, &gb_font_24, "Agora não", 220, 64, ota_nao);
    lv_obj_align(s_ota_nao, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_add_flag(s_ota_caixa, LV_OBJ_FLAG_HIDDEN);
}

static void atualizar_estados(lv_timer_t *t)
{
    (void)t;
    char b[160];
    // Wi-Fi
    wifi_estado_t w = wifi_estado();
    const char *ssid = wifi_ssid();
    switch (w) {
        case WIFI_LIGADO:    snprintf(b, sizeof b, "Ligado a \"%s\"", ssid); break;
        case WIFI_A_LIGAR:   snprintf(b, sizeof b, "A ligar a \"%s\"…", ssid); break;
        case WIFI_FALHOU:    snprintf(b, sizeof b, "Sem ligação a \"%s\" (tenta de novo)", ssid); break;
        case WIFI_ERRO_CHIP: snprintf(b, sizeof b, "Chip Wi-Fi não responde"); break;
        default:             snprintf(b, sizeof b, "Nenhuma rede escolhida"); break;
    }
    lv_label_set_text(s_cfg_wifi, b);
    lv_label_set_text(s_wf_estado, b);
    lv_label_set_text(s_wf_diag, wifi_diag());
    if (s_lista_pendente && !wifi_a_procurar()) {
        s_lista_pendente = false;
        encher_lista();
    }

    // atualizações
    gps_data_t g;
    gps_get(&g);
    ota_movimento(g.valid && esp_timer_get_time() - g.last_update_us < 3000000, g.speed_kmh);
    bool parado = ota_parado();
    ota_estado_t o = ota_estado();
    switch (o) {
        case OTA_A_VERIFICAR:   snprintf(b, sizeof b, "A procurar versão nova…"); break;
        case OTA_EM_DIA:        snprintf(b, sizeof b, "Versão %s é a mais recente", s_versao); break;
        case OTA_DISPONIVEL:    {
            // diz sempre qual está instalada, para não se confundir com a encontrada
            const char *nv = ota_versao_nova();
            snprintf(b, sizeof b, "Instalada: %s  •  Nova: %s%s", s_versao, nv[0] == 'v' ? nv + 1 : nv,
                     parado ? "" : " (pare para instalar)");
            break;
        }
        case OTA_A_DESCARREGAR: snprintf(b, sizeof b, "A instalar… %d%%", ota_progresso()); break;
        case OTA_PRONTA:        snprintf(b, sizeof b, "Versão %s instalada: reinicia quando parar", ota_versao_nova()); break;
        case OTA_ERRO:          snprintf(b, sizeof b, "%s", ota_erro()); break;
        default:                snprintf(b, sizeof b, w == WIFI_LIGADO ? "Versão %s" : "Precisa de Wi-Fi (versão %s)", s_versao); break;
    }
    lv_label_set_text(s_cfg_ota, b);
    char tt[80];
    clima_texto(tt, sizeof tt);
    lv_label_set_text(s_cfg_temp, tt);

    // caixa da atualização: só com o camião parado. Ao arrancar sai da frente (a descarga
    // continua) e volta na paragem seguinte.
    bool cx = !lv_obj_has_flag(s_ota_caixa, LV_OBJ_FLAG_HIDDEN);
    bool bts = false, barra_v = false;   // botões / barra de progresso
    if (o == OTA_DISPONIVEL) {
        cx = parado;
        bts = true;
        if (!ota_aceite()) snprintf(b, sizeof b, "Há uma versão nova do GuardBox: %s\nInstalar agora?", ota_versao_nova());
        else if (w != WIFI_LIGADO) snprintf(b, sizeof b, "Sem Wi-Fi: veja o hotspot do telefone.\nQuando voltar, começa sozinho.");
        else snprintf(b, sizeof b, "A começar…");
    } else if (o == OTA_A_DESCARREGAR) {
        cx = parado;
        barra_v = true;
        int nt = ota_tentativa();
        int k = snprintf(b, sizeof b, "A instalar a versão %s…  %d%%\nNão desligue o GuardBox", ota_versao_nova(), ota_progresso());
        if (w != WIFI_LIGADO) snprintf(b + k, sizeof b - k, "\nSem Wi-Fi: à espera do hotspot");
        else if (nt > 1) snprintf(b + k, sizeof b - k, "\nA ligação caiu: a continuar (%d.ª vez)", nt);
        lv_bar_set_value(s_ota_barra, ota_progresso(), LV_ANIM_OFF);
    } else if (o == OTA_PRONTA) {
        cx = parado;
        barra_v = true;
        lv_bar_set_value(s_ota_barra, 100, LV_ANIM_OFF);
        snprintf(b, sizeof b, "Versão %s instalada\nA reiniciar…", ota_versao_nova());
    } else if (o == OTA_ERRO) {
        if (!parado) cx = false;
        snprintf(b, sizeof b, "A atualização falhou\n%s", ota_erro());
    } else cx = false;
    if (cx) {
        lv_label_set_text(s_ota_txt, b);
        mostrar(s_ota_sim, bts && !ota_aceite());
        mostrar(s_ota_nao, !barra_v);
        lv_label_set_text(lv_obj_get_child(s_ota_nao, 0), bts ? "Agora não" : "Fechar");
        mostrar(s_ota_barra, barra_v);
    }
    mostrar(s_ota_caixa, cx);
}

static void fmt_dur(char *b, size_t n, int32_t seg);
static void criar_amplitude(void);
static void criar_rodape(void);

static void criar_painel(void)
{
    s_painel = tela_nova();

    // barra de cima
    lv_obj_t *nome = rotulo(s_painel, &gb_font_24, COR_TEXTO, "GuardBox");
    lv_obj_align(nome, LV_ALIGN_TOP_LEFT, 22, 14);
    s_hora = rotulo(s_painel, &gb_font_34, COR_TEXTO, "--:--");
    lv_obj_align(s_hora, LV_ALIGN_TOP_MID, -110, 8);
    s_data = rotulo(s_painel, &gb_font_24, COR_FRACO, "");
    lv_obj_align(s_data, LV_ALIGN_TOP_LEFT, 356, 19);   // à direita do relógio
    s_temp = rotulo(s_painel, &gb_font_24, COR_TEXTO, "");   // temperatura no local (clima.c)
    lv_obj_align(s_temp, LV_ALIGN_TOP_LEFT, 484, 19);
    // internet: verde = ligado, amarelo = a ligar, cinzento apagado = sem internet
    s_net = rotulo(s_painel, &lv_font_montserrat_20, COR_FRACO, LV_SYMBOL_WIFI);
    lv_obj_align(s_net, LV_ALIGN_TOP_RIGHT, -140, 18);
    lv_obj_set_style_opa(s_net, LV_OPA_40, 0);
    // tacógrafo pela ponte: verde = a receber dados, amarelo = a ligar, escondido = sem ligação
    s_bt = rotulo(s_painel, &lv_font_montserrat_20, COR_FRACO, LV_SYMBOL_BLUETOOTH);
    lv_obj_align(s_bt, LV_ALIGN_TOP_RIGHT, -172, 18);
    lv_obj_add_flag(s_bt, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *ico = rotulo(s_painel, &lv_font_montserrat_20, COR_DESTAQUE, LV_SYMBOL_GPS);
    lv_obj_align(ico, LV_ALIGN_TOP_RIGHT, -96, 18);
    s_sats = rotulo(s_painel, &gb_font_24, COR_TEXTO, "–");
    lv_obj_align(s_sats, LV_ALIGN_TOP_RIGHT, -60, 14);
    s_sats_txt = rotulo(s_painel, &gb_font_18, COR_FRACO, "sat");
    lv_obj_align(s_sats_txt, LV_ALIGN_TOP_RIGHT, -22, 18);

    // botão do menu (configurações)
    lv_obj_t *menu = lv_btn_create(s_painel);
    lv_obj_remove_style_all(menu);
    lv_obj_set_size(menu, 64, 48);
    lv_obj_align(menu, LV_ALIGN_TOP_LEFT, 150, 4);
    lv_obj_set_style_bg_color(menu, COR_CARTAO, 0);
    lv_obj_set_style_bg_opa(menu, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(menu, COR_DESTAQUE, LV_STATE_PRESSED);
    lv_obj_set_style_radius(menu, 12, 0);
    lv_obj_set_ext_click_area(menu, 12);
    lv_obj_add_event_cb(menu, abrir_config, LV_EVENT_CLICKED, NULL);
    lv_obj_t *mi = rotulo(menu, &lv_font_montserrat_20, COR_TEXTO, LV_SYMBOL_SETTINGS);
    lv_obj_center(mi);

    // velocímetro (lado esquerdo)
    s_arco = lv_arc_create(s_painel);
    lv_obj_set_size(s_arco, 400, 400);
    lv_obj_align(s_arco, LV_ALIGN_LEFT_MID, 40, 34);
    lv_arc_set_rotation(s_arco, 135);
    lv_arc_set_bg_angles(s_arco, 0, 270);
    lv_arc_set_range(s_arco, 0, VEL_MAX_ARCO);
    lv_arc_set_value(s_arco, 0);
    lv_obj_remove_style(s_arco, NULL, LV_PART_KNOB);
    lv_obj_clear_flag(s_arco, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(s_arco, 26, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_arco, 26, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_arco, COR_CARTAO, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_arco, COR_DESTAQUE, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(s_arco, true, LV_PART_INDICATOR);

    s_vel = rotulo(s_painel, &gb_font_speed, COR_DESTAQUE, "--");
    // largura fixa e texto centrado: "8", "88" e "103" ficam sempre no meio do arco
    lv_obj_set_width(s_vel, 400);
    lv_obj_set_style_text_align(s_vel, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align_to(s_vel, s_arco, LV_ALIGN_CENTER, 0, -12);
    s_kmh = rotulo(s_painel, &gb_font_24, COR_FRACO, "km/h");
    lv_obj_align_to(s_kmh, s_arco, LV_ALIGN_CENTER, 0, 90);   // logo por baixo do número
    // pausa no velocímetro: "PAUSA" por cima do número e "faltam X min" por baixo
    s_pz_tit = rotulo(s_painel, &gb_font_24, lv_color_hex(0x4FA3F7), "PAUSA");
    lv_obj_set_width(s_pz_tit, 260);
    lv_obj_set_style_text_align(s_pz_tit, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align_to(s_pz_tit, s_arco, LV_ALIGN_CENTER, 0, -112);
    s_pz_sub = rotulo(s_painel, &gb_font_24, COR_TEXTO, "");
    lv_obj_set_width(s_pz_sub, 290);
    lv_obj_set_style_text_align(s_pz_sub, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align_to(s_pz_sub, s_arco, LV_ALIGN_CENTER, 0, 96);
    lv_obj_add_flag(s_pz_tit, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_pz_sub, LV_OBJ_FLAG_HIDDEN);
    // descanso: corte branco nas 9 h (9/11 dos 270° do arco, ~356°) e etiquetas 9h / 11h
    s_ds_c9 = lv_obj_create(s_painel);
    lv_obj_remove_style_all(s_ds_c9);
    lv_obj_set_size(s_ds_c9, 42, 5);
    lv_obj_set_style_bg_color(s_ds_c9, COR_TEXTO, 0);
    lv_obj_set_style_bg_opa(s_ds_c9, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_ds_c9, 2, 0);
    lv_obj_clear_flag(s_ds_c9, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align_to(s_ds_c9, s_arco, LV_ALIGN_CENTER, 187, -13);
    s_ds_l9 = rotulo(s_painel, &gb_font_18, COR_TEXTO, "9h");
    lv_obj_align_to(s_ds_l9, s_arco, LV_ALIGN_CENTER, 226, -16);
    s_ds_l11 = rotulo(s_painel, &gb_font_18, COR_TEXTO, "11h");
    lv_obj_align_to(s_ds_l11, s_arco, LV_ALIGN_CENTER, 160, 160);
    lv_obj_add_flag(s_ds_c9, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_ds_l9, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_ds_l11, LV_OBJ_FLAG_HIDDEN);

    // coluna da direita
    lv_obj_t *col = lv_obj_create(s_painel);
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, 270, 360);
    lv_obj_align(col, LV_ALIGN_TOP_RIGHT, -20, 62);
    lv_obj_clear_flag(col, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *lim = cartao(col, 0, 0, 270, 84);
    lv_obj_set_style_pad_ver(lim, 10, 0);
    lv_obj_t *lt = rotulo(lim, &gb_font_18, COR_FRACO, "Limite do caminhão");
    lv_obj_align(lt, LV_ALIGN_TOP_LEFT, 0, 0);
    char lbuf[24];
    snprintf(lbuf, sizeof lbuf, "%d km/h", g_cfg.limite_kmh);
    s_lim_valor = rotulo(lim, &gb_font_34, COR_TEXTO, lbuf);
    lv_obj_align(s_lim_valor, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    lv_obj_t *e = cartao(col, 0, 92, 270, 84);
    lv_obj_set_style_pad_ver(e, 10, 0);
    lv_obj_t *et = rotulo(e, &gb_font_18, COR_FRACO, "GPS");
    lv_obj_align(et, LV_ALIGN_TOP_LEFT, 0, 0);
    s_estado = rotulo(e, &gb_font_18, COR_AMARELO, "Iniciando…");
    lv_obj_set_width(s_estado, 242);
    lv_label_set_long_mode(s_estado, LV_LABEL_LONG_WRAP);
    lv_obj_align(s_estado, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    criar_cartoes_painel(col);
    criar_rodape();
    criar_amplitude();

    // faixa de aviso (escondida até passar do limite)
    s_aviso = lv_obj_create(s_painel);
    lv_obj_remove_style_all(s_aviso);
    lv_obj_set_size(s_aviso, 460, 130);
    lv_obj_align(s_aviso, LV_ALIGN_BOTTOM_LEFT, 10, -30);   // acima da moldura de baixo
    lv_obj_set_style_bg_color(s_aviso, COR_VERMELHO, 0);
    lv_obj_set_style_bg_opa(s_aviso, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_aviso, 14, 0);
    s_aviso_txt = rotulo(s_aviso, &gb_font_24, lv_color_white(), "");
    lv_obj_align(s_aviso_txt, LV_ALIGN_TOP_MID, 0, 8);
    s_aviso_num = rotulo(s_aviso, &gb_font_56, lv_color_white(), "");
    lv_obj_align(s_aviso_num, LV_ALIGN_BOTTOM_MID, 0, -6);
    lv_obj_add_flag(s_aviso, LV_OBJ_FLAG_HIDDEN);

    lv_timer_create(atualizar_painel, 100, NULL);
}

// ================================================================ TacoGuard, SpeedGuard e avisos
static lv_obj_t *s_taco, *s_radar, *s_park_tela;
static lv_obj_t *s_pn_taco_tit, *s_pn_taco_val, *s_pn_rad_tit, *s_pn_rad_val;
static lv_obj_t *s_rod, *s_rod_bar, *s_rod_txt, *s_rod_falta;   // rodapé do painel: condução contínua
static lv_obj_t *s_am, *s_am_bar, *s_am_corte, *s_am_l13, *s_am_topo, *s_am_tit, *s_am_val;   // barra da amplitude

static void fmt_hm(char *b, size_t n, int32_t seg)
{
    if (seg < 0) seg = 0;
    snprintf(b, n, "%ldh%02ld", (long)(seg / 3600), (long)((seg % 3600) / 60));
}

static void fmt_hora(char *b, size_t n, int64_t utc)
{
    int64_t l = config_hora_local(utc);
    int64_t d = ((l % 86400) + 86400) % 86400;
    snprintf(b, n, "%02d:%02d", (int)(d / 3600), (int)((d % 3600) / 60));
}

static const char *ativ_txt(taco_ativ_t a)
{
    switch (a) {
        case TACO_CONDUCAO: return "Condução";
        case TACO_MARTELO:  return "Martelo";
        case TACO_PAUSA:    return "Pausa";
        case TACO_CARGA:    return "Carga / descarga";
        default:            return "Jornada fechada";
    }
}

static lv_color_t ativ_cor(taco_ativ_t a)
{
    switch (a) {
        case TACO_CONDUCAO: return COR_DESTAQUE;
        case TACO_PAUSA:    return lv_color_hex(0x4FA3F7);
        case TACO_MARTELO:
        case TACO_CARGA:    return COR_AMARELO;
        default:            return COR_FRACO;
    }
}

static void abrir_taco(lv_event_t *e)  { (void)e; ir_para(s_taco, true); }
static void abrir_radar(lv_event_t *e) { (void)e; ir_para(s_radar, true); }
static void voltar_radar(lv_event_t *e) { (void)e; ir_para(s_radar, false); }

// A condução arredonda para o minuto de cima, como o tacógrafo, e o que falta para o de baixo:
// assim os dois somam sempre 4h30 (5h30 no Brasil) e nunca mostra mais tempo do que há.
static int32_t minuto_cima(int32_t seg) { return (seg + 59) / 60 * 60; }

// rodapé do painel: condução desde a última pausa, na cor da condução, a encher até às
// 4h30 (Brasil: 5h30); passado o limite fica vermelha. Só com a jornada aberta.
static void criar_rodape(void)
{
    s_rod = lv_obj_create(s_painel);
    lv_obj_remove_style_all(s_rod);
    lv_obj_set_size(s_rod, 760, 36);
    lv_obj_align(s_rod, LV_ALIGN_TOP_LEFT, 20, 428);   // acima da moldura de baixo
    lv_obj_set_style_bg_color(s_rod, COR_CARTAO, 0);
    lv_obj_set_style_bg_opa(s_rod, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_rod, 10, 0);
    lv_obj_clear_flag(s_rod, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_rod, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_rod, abrir_taco, LV_EVENT_CLICKED, NULL);
    s_rod_txt = rotulo(s_rod, &gb_font_24, COR_TEXTO, "");
    lv_obj_align(s_rod_txt, LV_ALIGN_LEFT_MID, 14, 0);
    s_rod_falta = rotulo(s_rod, &gb_font_24, COR_TEXTO, "");
    lv_obj_align(s_rod_falta, LV_ALIGN_RIGHT_MID, -14, 0);
    s_rod_bar = lv_bar_create(s_rod);
    lv_obj_set_size(s_rod_bar, 356, 20);
    lv_obj_align(s_rod_bar, LV_ALIGN_LEFT_MID, 214, 0);
    lv_bar_set_range(s_rod_bar, 0, 1000);
    lv_obj_set_style_bg_color(s_rod_bar, lv_color_hex(0x2A323B), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_rod_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_clear_flag(s_rod_bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_rod, LV_OBJ_FLAG_HIDDEN);
}

static void atualizar_rodape(const taco_info_t *t)
{
    // o aviso de velocidade ocupa este canto: enquanto está no ecrã, o rodapé sai
    if (!t->aberta || !t->tem_hora || !lv_obj_has_flag(s_aviso, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_add_flag(s_rod, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    char b[48], x[16];
    bool passou = t->cond_cont >= t->lim_cont;
    lv_color_t cor = passou ? COR_VERMELHO : ativ_cor(TACO_CONDUCAO);
    fmt_hm(x, sizeof x, minuto_cima(t->cond_cont));
    snprintf(b, sizeof b, "Condução %s", x);
    lv_label_set_text(s_rod_txt, b);
    fmt_hm(x, sizeof x, passou ? minuto_cima(t->cond_cont - t->lim_cont) : t->falta_pausa);
    snprintf(b, sizeof b, passou ? "passou %s" : "faltam %s", x);
    lv_label_set_text(s_rod_falta, b);
    lv_obj_set_style_text_color(s_rod_falta, passou ? COR_VERMELHO : COR_TEXTO, 0);
    int32_t v = passou ? 1000 : (int32_t)((int64_t)t->cond_cont * 1000 / t->lim_cont);
    lv_bar_set_value(s_rod_bar, v, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_rod_bar, cor, LV_PART_INDICATOR);
    lv_obj_clear_flag(s_rod, LV_OBJ_FLAG_HIDDEN);
}

// barra vertical da amplitude, entre o velocímetro e os cartões: enche de baixo para cima
// desde o início da jornada até às 15 h, com um corte nas 13 h (Brasil: só até às 13 h).
#define AM_ALT 282
static void criar_amplitude(void)
{
    // área transparente (também serve de botão); as posições são relativas a (444, 58)
    s_am = lv_obj_create(s_painel);
    lv_obj_remove_style_all(s_am);
    lv_obj_set_pos(s_am, 444, 58);
    lv_obj_set_size(s_am, 62, 364);
    lv_obj_clear_flag(s_am, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_am, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_am, abrir_taco, LV_EVENT_CLICKED, NULL);

    s_am_topo = rotulo(s_am, &gb_font_18, COR_TEXTO, "15h");
    lv_obj_align(s_am_topo, LV_ALIGN_TOP_RIGHT, 0, 2);
    s_am_bar = lv_bar_create(s_am);
    lv_obj_set_size(s_am_bar, 22, AM_ALT);
    lv_obj_set_pos(s_am_bar, 35, 26);
    lv_bar_set_range(s_am_bar, 0, 1000);
    lv_obj_set_style_radius(s_am_bar, 7, LV_PART_MAIN);
    lv_obj_set_style_radius(s_am_bar, 7, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_am_bar, lv_color_hex(0x2A323B), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_am_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_clear_flag(s_am_bar, LV_OBJ_FLAG_CLICKABLE);

    s_am_corte = lv_obj_create(s_am);
    lv_obj_remove_style_all(s_am_corte);
    lv_obj_set_size(s_am_corte, 30, 4);
    lv_obj_set_pos(s_am_corte, 31, 26 + AM_ALT * 2 / 15 - 2);
    lv_obj_set_style_bg_color(s_am_corte, COR_TEXTO, 0);
    lv_obj_set_style_bg_opa(s_am_corte, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_am_corte, LV_OBJ_FLAG_CLICKABLE);
    s_am_l13 = rotulo(s_am, &gb_font_18, COR_TEXTO, "13h");
    lv_obj_align(s_am_l13, LV_ALIGN_TOP_RIGHT, -34, 26 + AM_ALT * 2 / 15 - 11);

    // nome na vertical, uma letra por linha
    lv_obj_t *n = rotulo(s_am, &gb_font_18, COR_FRACO, "A\nM\nP\nL\nI\nT\nU\nD\nE");
    lv_obj_set_width(n, 24);
    lv_obj_set_style_text_align(n, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_line_space(n, -3, 0);
    lv_obj_set_pos(n, 4, 86);

    // quanto falta, por baixo da barra (fora da área: é mais largo do que ela)
    s_am_tit = rotulo(s_painel, &gb_font_18, COR_FRACO, "");
    lv_obj_align(s_am_tit, LV_ALIGN_TOP_RIGHT, -299, 370);
    s_am_val = rotulo(s_painel, &gb_font_24, COR_TEXTO, "");
    lv_obj_align(s_am_val, LV_ALIGN_TOP_RIGHT, -299, 392);
    lv_obj_add_flag(s_am, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_am_tit, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_am_val, LV_OBJ_FLAG_HIDDEN);
}

static void atualizar_amplitude(const taco_info_t *t)
{
    bool ver = t->aberta && t->tem_hora;
    // o aviso de velocidade ocupa o canto do texto; a barra continua à vista
    bool txt = ver && lv_obj_has_flag(s_aviso, LV_OBJ_FLAG_HIDDEN);
    mostrar(s_am, ver);
    mostrar(s_am_tit, txt);
    mostrar(s_am_val, txt);
    if (!ver) return;

    const int32_t h13 = 13 * 3600, h15 = 15 * 3600;
    int32_t seg = (int32_t)(t->agora - t->inicio);
    if (seg < 0) seg = 0;
    int32_t topo = t->brasil ? h13 : h15;
    // as 15 h só valem na Europa e com descansos reduzidos por gastar
    int32_t limite = !t->brasil && t->red_disp > 0 ? h15 : h13;
    bool passou = seg >= limite;
    bool extra = !passou && seg >= h13;
    lv_color_t cor = passou ? COR_VERMELHO : extra ? COR_AMARELO : COR_DESTAQUE;

    lv_label_set_text(s_am_topo, t->brasil ? "13h" : "15h");
    lv_obj_set_style_text_color(s_am_topo, limite == topo ? COR_TEXTO : COR_FRACO, 0);
    mostrar(s_am_corte, !t->brasil);
    mostrar(s_am_l13, !t->brasil);
    lv_bar_set_value(s_am_bar, seg >= topo ? 1000 : (int32_t)((int64_t)seg * 1000 / topo), LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_am_bar, cor, LV_PART_INDICATOR);

    // conta primeiro para as 13 h; passadas essas, para as 15 h (se ainda as há)
    char x[16];
    fmt_hm(x, sizeof x, passou ? seg - limite : (extra ? h15 : h13) - seg);
    lv_label_set_text(s_am_tit, passou ? "passou" : "faltam");
    lv_label_set_text(s_am_val, x);
    lv_obj_set_style_text_color(s_am_val, passou || extra ? cor : COR_TEXTO, 0);
}

// o que o círculo do velocímetro conta com o camião parado: pausa, descanso, carga ou martelo
static void atualizar_circulo(const taco_info_t *t)
{
    // jornada fechada: o descanso diário vai para o círculo do velocímetro (sem rodapé)
    s_ds_ativo = !t->aberta && t->tem_hora && t->fim_anterior > 0;
    if (s_ds_ativo) {
        s_ds_seg = (int32_t)(t->agora - t->fim_anterior);
        s_ds_fim = t->fim_anterior;
        s_ds_red = t->red_disp > 0;
        s_ds_br = t->brasil;
    }
    bool parado = t->aberta && t->parado && t->tem_hora;
    s_cg_martelo = t->atividade == TACO_MARTELO;
    s_cg_ativo = parado && (t->atividade == TACO_CARGA || s_cg_martelo);
    if (s_cg_ativo) s_cg_seg = t->seg_atual;
    s_pz_ativo = parado && t->atividade == TACO_PAUSA;
    if (s_pz_ativo) {
        s_pz_seg = t->seg_atual;
        s_pz_alvo = t->pz_alvo;   // 45 min (30 na 2.ª parte); Brasil: o que falta dos 30
        s_pz_feita = t->pausa_feita;
    }
}

// cartões do painel (coluna da direita, por baixo do GPS): TacoGuard e SpeedGuard
static void criar_cartoes_painel(lv_obj_t *col)
{
    lv_obj_t *t = cartao(col, 0, 184, 270, 84);
    lv_obj_set_style_pad_ver(t, 10, 0);
    lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(t, lv_color_hex(0x232A32), LV_STATE_PRESSED);
    lv_obj_add_event_cb(t, abrir_taco, LV_EVENT_CLICKED, NULL);
    s_pn_taco_tit = rotulo(t, &gb_font_18, COR_FRACO, "TacoGuard");
    lv_obj_set_width(s_pn_taco_tit, 242);
    lv_label_set_long_mode(s_pn_taco_tit, LV_LABEL_LONG_DOT);
    lv_obj_align(s_pn_taco_tit, LV_ALIGN_TOP_LEFT, 0, 0);
    s_pn_taco_val = rotulo(t, &gb_font_24, COR_TEXTO, "Jornada fechada");
    lv_obj_set_width(s_pn_taco_val, 242);
    lv_label_set_long_mode(s_pn_taco_val, LV_LABEL_LONG_DOT);
    lv_obj_align(s_pn_taco_val, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    lv_obj_t *r = cartao(col, 0, 276, 270, 84);
    lv_obj_set_style_pad_ver(r, 8, 0);
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(r, lv_color_hex(0x232A32), LV_STATE_PRESSED);
    lv_obj_add_event_cb(r, abrir_radar, LV_EVENT_CLICKED, NULL);
    s_pn_rad_tit = rotulo(r, &gb_font_18, COR_FRACO, "SpeedGuard  •  park");
    lv_obj_set_width(s_pn_rad_tit, 242);
    lv_label_set_long_mode(s_pn_rad_tit, LV_LABEL_LONG_DOT);
    lv_obj_align(s_pn_rad_tit, LV_ALIGN_TOP_LEFT, 0, 0);
    s_pn_rad_val = rotulo(r, &gb_font_18, COR_TEXTO, "–");
    lv_obj_set_size(s_pn_rad_val, 242, 44);   // nome do park em até duas linhas
    lv_label_set_long_mode(s_pn_rad_val, LV_LABEL_LONG_DOT);
    lv_obj_align(s_pn_rad_val, LV_ALIGN_BOTTOM_LEFT, 0, 0);
}

// ---------------------------------------------------------------- confirmação
static acao_t s_conf_acao;

static void conf_cb(lv_event_t *e)
{
    lv_obj_t *mb = lv_event_get_current_target(e);
    const char *t = lv_msgbox_get_active_btn_text(mb);
    if (t && !strcmp(t, "Sim") && s_conf_acao) s_conf_acao();
    lv_msgbox_close(mb);
}

static void confirmar(const char *titulo, const char *texto, acao_t acao)
{
    static const char *btns[] = {"Não", "Sim", ""};
    s_conf_acao = acao;
    lv_obj_t *mb = lv_msgbox_create(NULL, titulo, texto, btns, false);
    lv_obj_set_width(mb, 520);
    lv_obj_center(mb);
    lv_obj_set_style_bg_color(mb, COR_CARTAO, 0);
    lv_obj_set_style_border_color(mb, COR_DESTAQUE, 0);
    lv_obj_set_style_border_width(mb, 3, 0);
    lv_obj_set_style_radius(mb, 18, 0);
    lv_obj_set_style_text_color(mb, COR_TEXTO, 0);
    lv_obj_set_style_text_font(mb, &gb_font_24, 0);
    lv_obj_t *bt = lv_msgbox_get_btns(mb);
    lv_obj_set_height(bt, 70);
    lv_obj_set_style_text_font(bt, &gb_font_24, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(bt, lv_color_hex(0x2A323B), LV_PART_ITEMS);
    lv_obj_set_style_text_color(bt, COR_TEXTO, LV_PART_ITEMS);
    lv_btnmatrix_set_btn_width(bt, 0, 1);
    lv_obj_add_event_cb(mb, conf_cb, LV_EVENT_VALUE_CHANGED, NULL);
}

// ---------------------------------------------------------------- tela TacoGuard
static lv_obj_t *s_tg_estado, *s_tg_tempo, *s_tg_b_ini, *s_tg_b_fim, *s_tg_b_reab, *s_tg_ativ;
static lv_obj_t *s_tg_pode, *s_tg_pode_sub, *s_tg_cont, *s_tg_cont_bar, *s_tg_cont_sub;
static lv_obj_t *s_tg_dia, *s_tg_dia_bar, *s_tg_dia_sub, *s_tg_amp, *s_tg_sem, *s_tg_sem_bar, *s_tg_2sem, *s_tg_2sem_bar;
static lv_obj_t *s_tg_infr, *s_tg_hist;
static lv_obj_t *s_tg_cont_tit, *s_tg_dia_tit, *s_tg_sem_tit, *s_tg_nota;   // mudam com as regras

static void j_iniciar(void) { taco_iniciar_jornada(); }
static void j_encerrar(void) { taco_encerrar_jornada(); }
static void j_reabrir(void) { taco_reabrir_jornada(); }
static void tg_ini_cb(lv_event_t *e)  { (void)e; confirmar("Iniciar jornada", "Abrir a jornada agora?", j_iniciar); }
static void tg_fim_cb(lv_event_t *e)  { (void)e; confirmar("Encerrar jornada", "Encerrar a jornada e começar o descanso?", j_encerrar); }
static void tg_reab_cb(lv_event_t *e) { (void)e; confirmar("Reabrir jornada", "Reabrir a última jornada e continuar a contagem?", j_reabrir); }

static void tg_ativ_cb(lv_event_t *e)
{
    lv_obj_t *bm = lv_event_get_target(e);
    uint16_t id = lv_btnmatrix_get_selected_btn(bm);
    static const taco_ativ_t m[] = {TACO_PAUSA, TACO_MARTELO, TACO_CARGA};
    if (id < 3) taco_definir_atividade(m[id]);
}

static lv_obj_t *barra(lv_obj_t *pai, lv_color_t cor)
{
    lv_obj_t *b = lv_bar_create(pai);
    lv_obj_set_size(b, 300, 16);
    lv_bar_set_range(b, 0, 1000);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x2A323B), LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, cor, LV_PART_INDICATOR);
    return b;
}

static lv_obj_t *matriz(lv_obj_t *pai, const char **mapa, int w, int h)
{
    lv_obj_t *bm = lv_btnmatrix_create(pai);
    lv_btnmatrix_set_map(bm, mapa);
    lv_obj_set_size(bm, w, h);
    lv_obj_set_style_bg_opa(bm, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(bm, 0, 0);
    lv_obj_set_style_pad_all(bm, 0, 0);
    lv_obj_set_style_pad_gap(bm, 8, 0);
    lv_obj_set_style_text_font(bm, &gb_font_18, LV_PART_ITEMS);
    lv_obj_set_style_text_color(bm, COR_TEXTO, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(bm, lv_color_hex(0x2A323B), LV_PART_ITEMS);
    lv_obj_set_style_bg_color(bm, COR_DESTAQUE, LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(bm, COR_DESTAQUE, LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_text_color(bm, lv_color_hex(0x0E1114), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_radius(bm, 12, LV_PART_ITEMS);
    lv_obj_set_style_border_width(bm, 0, LV_PART_ITEMS);
    return bm;
}

static lv_obj_t *lista_rola(lv_obj_t *tela, int h)
{
    lv_obj_t *l = lv_obj_create(tela);
    lv_obj_remove_style_all(l);
    lv_obj_set_size(l, 784, h);
    lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_flex_flow(l, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(l, 10, 0);
    lv_obj_set_style_pad_left(l, 12, 0);
    lv_obj_set_style_pad_bottom(l, 44, 0);   // o fundo do ecrã fica escondido pela moldura
    lv_obj_set_scroll_dir(l, LV_DIR_VER);
    return l;
}

// cartão de lista com título pequeno em cima
static lv_obj_t *cartao_l(lv_obj_t *lista, int h, const char *titulo)
{
    lv_obj_t *c = cartao(lista, 0, 0, 760, h);
    lv_obj_t *t = rotulo(c, &gb_font_18, COR_FRACO, titulo);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);
    return c;
}

// ---- ponte Bluetooth do tacógrafo (ESP32-WROOM-32D)
static lv_obj_t *s_tg_bt, *s_tg_bt_sub, *s_pin_tela, *s_pin_ta;

static void voltar_taco(lv_event_t *e) { (void)e; ir_para(s_taco, false); }

static void pin_ok(lv_event_t *e)
{
    (void)e;
    const char *t = lv_textarea_get_text(s_pin_ta);
    if (t[0]) ponte_enviar_pin(t);
    ir_para(s_taco, false);
}

static void abrir_pin(void)
{
    lv_textarea_set_text(s_pin_ta, "");
    ir_para(s_pin_tela, true);
}

static void bt_pin_cb(lv_event_t *e)  { (void)e; abrir_pin(); }
static void bt_proc_cb(lv_event_t *e) { (void)e; ponte_procurar(); }
static void bt_esq_cb(lv_event_t *e)  { (void)e; ponte_esquecer(); }

static void criar_pin_tela(void)
{
    s_pin_tela = tela_nova();
    botao_voltar(s_pin_tela, voltar_taco);
    lv_obj_t *tit = rotulo(s_pin_tela, &gb_font_24, COR_TEXTO, "PIN que aparece no tacógrafo");
    lv_obj_align(tit, LV_ALIGN_TOP_LEFT, 186, 22);
    s_pin_ta = lv_textarea_create(s_pin_tela);
    lv_textarea_set_one_line(s_pin_ta, true);
    lv_textarea_set_accepted_chars(s_pin_ta, "0123456789");
    lv_textarea_set_max_length(s_pin_ta, 16);
    lv_obj_set_size(s_pin_ta, 560, 56);
    lv_obj_align(s_pin_ta, LV_ALIGN_TOP_LEFT, 16, 76);
    lv_obj_set_style_text_font(s_pin_ta, &gb_font_24, 0);
    lv_obj_set_style_bg_color(s_pin_ta, COR_CARTAO, 0);
    lv_obj_set_style_text_color(s_pin_ta, COR_TEXTO, 0);
    lv_obj_set_style_border_color(s_pin_ta, COR_DESTAQUE, 0);
    lv_obj_t *ok = botao(s_pin_tela, &gb_font_24, "Enviar", 180, 56, pin_ok);
    lv_obj_set_style_bg_color(ok, COR_DESTAQUE, 0);
    lv_obj_align(ok, LV_ALIGN_TOP_RIGHT, -16, 76);
    lv_obj_t *kb = lv_keyboard_create(s_pin_tela);
    lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_NUMBER);
    lv_obj_set_size(kb, 800, 330);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_text_font(kb, &lv_font_montserrat_20, 0);
    lv_keyboard_set_textarea(kb, s_pin_ta);
    lv_obj_add_event_cb(kb, pin_ok, LV_EVENT_READY, NULL);
}

static const char *tacho_ativ_txt(int a)
{
    static const char *T[] = {"Descanso", "Disponível", "Trabalho", "Condução"};
    return a >= 0 && a <= 3 ? T[a] : "–";
}

// "0h21" de um dado de minutos do tacógrafo, ou "–"
static void tacho_hm(char *b, size_t n, uint16_t did)
{
    int m;
    if (ponte_tacho_minutos(did, &m)) snprintf(b, n, "%dh%02d", m / 60, m % 60);
    else snprintf(b, n, "–");
}

static void atualizar_ponte_tela(const ponte_info_t *p)
{
    static const struct { const char *cod, *txt; } E[] = {
        {"INICIO", "A arrancar"}, {"PROCURA", "À procura do tacógrafo…"}, {"LIGANDO", "A ligar ao tacógrafo…"},
        {"PIN", "Escreva o PIN do tacógrafo"}, {"LIGADO", "Ligado ao tacógrafo"},
        {"SEMALVO", "Tacógrafo não encontrado"}, {"ERRO", "Sem ligação ao tacógrafo"},
    };
    char b[420];
    if (!p->presente && ponte_tacho_pela_placa()) {
        // sem a ponte, mas a receber do telefone pelo Wi-Fi da placa
        char c1[12], c2[12], c3[12], c4[12];
        tacho_hm(c1, sizeof c1, 0xF923);
        tacho_hm(c2, sizeof c2, 0xF925);
        tacho_hm(c3, sizeof c3, 0xF99A);
        tacho_hm(c4, sizeof c4, 0xF99B);
        lv_label_set_text(s_tg_bt, "Tacógrafo pelo telefone");
        lv_obj_set_style_text_color(s_tg_bt, COR_DESTAQUE, 0);
        snprintf(b, sizeof b, "Tacógrafo: %s  •  contínua %s  •  pausa %s\nDia %s  •  Semana %s\nPelo Wi-Fi da placa (app TacoGuard do telefone)",
                 tacho_ativ_txt(ponte_tacho_atividade()), c1, c2, c3, c4);
        lv_label_set_text(s_tg_bt_sub, b);
        return;
    }
    if (!p->presente) {
        lv_label_set_text(s_tg_bt, "Ponte não responde");
        lv_obj_set_style_text_color(s_tg_bt, COR_FRACO, 0);
        lv_label_set_text(s_tg_bt_sub, "Verificar os fios da ESP32: GPIO17 para GPIO29, GPIO16 para GPIO28, 5V e GND.");
        return;
    }
    const char *t = p->estado;
    for (size_t i = 0; i < sizeof E / sizeof E[0]; i++) if (!strcmp(E[i].cod, p->estado)) t = E[i].txt;
    lv_label_set_text(s_tg_bt, t);
    lv_color_t cor = COR_TEXTO;
    if (!strcmp(p->estado, "LIGADO")) cor = COR_DESTAQUE;
    else if (!strcmp(p->estado, "PIN")) cor = COR_AMARELO;
    else if (!strcmp(p->estado, "ERRO") || !strcmp(p->estado, "SEMALVO")) cor = COR_VERMELHO;
    // código do emparelhamento: o mesmo aparece no tacógrafo
    if (p->numero[0] && strcmp(p->estado, "LIGADO")) {
        snprintf(b, sizeof b, "Código %s  •  OK no tacógrafo", p->numero);
        lv_label_set_text(s_tg_bt, b);
        cor = COR_AMARELO;
    }
    lv_obj_set_style_text_color(s_tg_bt, cor, 0);
    int n = 0;
    int ativ = ponte_tacho_atividade();
    if (!strcmp(p->estado, "LIGADO") && ativ >= 0) {
        char c1[12], c2[12], c3[12], c4[12];
        tacho_hm(c1, sizeof c1, 0xF923);
        tacho_hm(c2, sizeof c2, 0xF925);
        tacho_hm(c3, sizeof c3, 0xF99A);
        tacho_hm(c4, sizeof c4, 0xF99B);
        n = snprintf(b, sizeof b, "Tacógrafo: %s  •  contínua %s  •  pausa %s\nDia %s  •  Semana %s\n",
                     tacho_ativ_txt(ativ), c1, c2, c3, c4);
    }
    n += snprintf(b + n, sizeof b - n, "%s%sponte v%s  •  %lu bytes recebidos",
                  p->detalhe, p->detalhe[0] ? "  •  " : "", p->versao[0] ? p->versao : "?",
                  (unsigned long)p->bytes);
    if (n < (int)sizeof b) {
        const char *w = !strcmp(p->wifi, "LIGADO") ? "ligado" : !strcmp(p->wifi, "LIGANDO") ? "a ligar" :
                        !strcmp(p->wifi, "FALHOU") ? "não liga" : "sem rede";
        n += snprintf(b + n, sizeof b - n, "\nWi-Fi da ponte: %s%s%s%s%s", w,
                      p->wifi_ssid[0] ? " (" : "", p->wifi_ssid, p->wifi_ssid[0] ? ")" : "",
                      p->ota[0] ? "  •  " : "");
        if (p->ota[0] && n < (int)sizeof b) n += snprintf(b + n, sizeof b - n, "%s", p->ota);
    }
    if (p->ult_erro[0] && strcmp(p->estado, "LIGADO") && n < (int)sizeof b)
        n += snprintf(b + n, sizeof b - n, "\nÚltimo erro: %s", p->ult_erro);
    if (p->vistos[0] && strcmp(p->estado, "LIGADO") && n < (int)sizeof b)
        n += snprintf(b + n, sizeof b - n, "\nVistos: %s", p->vistos);
    else if (p->ult_hex[0] && n < (int)sizeof b)
        snprintf(b + n, sizeof b - n, "\nÚltimos dados: %s", p->ult_hex);
    lv_label_set_text(s_tg_bt_sub, b);
}

// ---- detalhe de uma jornada (o que se fez)
static lv_obj_t *s_jd, *s_jd_tit, *s_jd_barra, *s_jd_ini, *s_jd_fim, *s_jd_tot, *s_jd_lista, *s_jd_rol;
static const char *s_dsem[] = {"Dom", "Seg", "Ter", "Qua", "Qui", "Sex", "Sáb"};

static void voltar_taco_jd(lv_event_t *e) { (void)e; ir_para(s_taco, false); }

// ---- apagar uma jornada do histórico: confirmação e 8 s para desfazer
static lv_obj_t *s_jd_apagar, *s_desf;
static lv_timer_t *s_desf_tm;
static int64_t s_jd_inicio_utc = 0;
static int s_jd_idx = -1;

static void desf_fim(lv_timer_t *t)
{
    (void)t;
    s_desf_tm = NULL;
    taco_esquecer_apagada();
    if (s_desf) lv_obj_add_flag(s_desf, LV_OBJ_FLAG_HIDDEN);
}

static void desf_cb(lv_event_t *e)
{
    (void)e;
    taco_desfazer_apagar();
    if (s_desf_tm) { lv_timer_del(s_desf_tm); s_desf_tm = NULL; }
    lv_obj_add_flag(s_desf, LV_OBJ_FLAG_HIDDEN);
}

static void mostrar_desfazer(void)
{
    if (!s_desf) {
        s_desf = lv_obj_create(lv_layer_top());
        lv_obj_remove_style_all(s_desf);
        lv_obj_set_size(s_desf, 560, 76);
        lv_obj_align(s_desf, LV_ALIGN_BOTTOM_MID, 0, -14);
        lv_obj_set_style_bg_color(s_desf, COR_CARTAO, 0);
        lv_obj_set_style_bg_opa(s_desf, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(s_desf, COR_VERMELHO, 0);
        lv_obj_set_style_border_width(s_desf, 3, 0);
        lv_obj_set_style_radius(s_desf, 18, 0);
        lv_obj_set_style_pad_all(s_desf, 10, 0);
        lv_obj_set_style_shadow_width(s_desf, 30, 0);
        lv_obj_set_style_shadow_color(s_desf, lv_color_black(), 0);
        lv_obj_clear_flag(s_desf, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_t *l = rotulo(s_desf, &gb_font_24, COR_TEXTO, "Jornada apagada");
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 8, 0);
        lv_obj_t *b = botao(s_desf, &gb_font_24, "Desfazer", 180, 54, desf_cb);
        lv_obj_set_style_text_color(lv_obj_get_child(b, 0), COR_DESTAQUE, 0);
        lv_obj_align(b, LV_ALIGN_RIGHT_MID, 0, 0);
    }
    lv_obj_clear_flag(s_desf, LV_OBJ_FLAG_HIDDEN);
    if (s_desf_tm) lv_timer_del(s_desf_tm);
    s_desf_tm = lv_timer_create(desf_fim, 8000, NULL);
    lv_timer_set_repeat_count(s_desf_tm, 1);
}

static void jd_apagar_sim(void)
{
    if (s_jd_idx < 0) return;
    if (taco_apagar_jornada(s_jd_inicio_utc)) {
        ir_para(s_taco, false);
        mostrar_desfazer();
    }
}

static void jd_apagar_cb(lv_event_t *e)
{
    (void)e;
    static char txt[120];
    snprintf(txt, sizeof txt, "Apagar a jornada\n%s?\nPode desfazer nos 8 s seguintes.", lv_label_get_text(s_jd_tit));
    confirmar("Apagar jornada", txt, jd_apagar_sim);
}

static void data_local(int64_t utc, int *dsem, int *dia, int *mes)
{
    int64_t z = config_hora_local(utc) / 86400;
    *dsem = (int)(((z + 4) % 7 + 7) % 7);
    z += 719468;   // dias -> data civil
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    *dia = (int)(doy - (153 * mp + 2) / 5 + 1);
    *mes = (int)(mp < 10 ? mp + 3 : mp - 9);
}

static void fmt_dur(char *b, size_t n, int32_t seg)
{
    if (seg < 3600) snprintf(b, n, "%ld min", (long)(seg / 60));
    else fmt_hm(b, n, seg);
}

static lv_color_t jd_cor(int a)
{
    switch (a) {
        case TACO_CONDUCAO: return COR_DESTAQUE;
        case TACO_PAUSA:    return lv_color_hex(0x4FA3F7);
        case TACO_MARTELO:  return COR_AMARELO;
        case TACO_CARGA:    return lv_color_hex(0xF0883E);
        default:            return lv_color_hex(0x3A434D);
    }
}

static const char *jd_nome(int a)
{
    switch (a) {
        case TACO_CONDUCAO: return "Condução";
        case TACO_PAUSA:    return "Pausa";
        case TACO_MARTELO:  return "Martelo";
        case TACO_CARGA:    return "Carga";   // curto: cabe na linha com as coordenadas
        default:            return "?";
    }
}

static void abrir_jornada(int idx)
{
    static taco_evento_t ev[160];
    taco_dia_t d;
    int n = taco_eventos(idx, &d, ev, 160);
    if (n < 0) return;
    int32_t total = (int32_t)(d.fim - d.inicio);
    if (total < 1) total = 1;

    char b[200], a[8], f[8], x[16], y[16], z[16], amp[16];
    int ds, dia, mes;
    data_local(d.inicio, &ds, &dia, &mes);
    fmt_hora(a, sizeof a, d.inicio);
    fmt_hora(f, sizeof f, d.fim);
    snprintf(b, sizeof b, "%s %d/%02d  •  %s–%s%s", s_dsem[ds], dia, mes, a, idx < 0 ? "agora" : f, idx < 0 ? " (aberta)" : "");
    lv_label_set_text(s_jd_tit, b);
    s_jd_idx = idx;
    s_jd_inicio_utc = d.inicio;
    if (idx < 0) lv_obj_add_flag(s_jd_apagar, LV_OBJ_FLAG_HIDDEN);   // a jornada aberta não se apaga
    else lv_obj_clear_flag(s_jd_apagar, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(s_jd_ini, a);
    lv_label_set_text(s_jd_fim, idx < 0 ? "agora" : f);

    fmt_hm(x, sizeof x, d.cond);
    fmt_hm(y, sizeof y, d.trab);
    fmt_hm(z, sizeof z, d.pausa);
    fmt_hm(amp, sizeof amp, total);
    snprintf(b, sizeof b, "Condução %s  •  martelo %s  •  pausas %s\nAmplitude %s  •  %.0f km  •  infrações: %d",
             x, y, z, amp, d.km, d.infr);
    lv_label_set_text(s_jd_tot, b);
    lv_obj_set_style_text_color(s_jd_tot, d.infr ? COR_VERMELHO : COR_TEXTO, 0);

    // faixa do tempo, como no tacógrafo
    lv_obj_clean(s_jd_barra);
    const int W = 732;
    int32_t t0 = 0;
    int ativ = -1;   // antes do primeiro registo: desconhecido (cinzento)
    int i_ativ = 0;  // evento em que começou a atividade
    static char lista[13000];
    int p = 0;
    lista[0] = 0;
    for (int i = 0; i <= n; i++) {
        bool fim = i == n;
        if (!fim && ev[i].tipo >= 10) {
            char h[8];
            fmt_hora(h, sizeof h, d.inicio + ev[i].t);
            const char *q = ev[i].tipo == TEV_INFR_VEL ? "excesso de velocidade"
                          : ev[i].tipo == TEV_INFR_PAUSA ? "tempo de condução sem pausa" : "limite diário excedido";
            if (p < (int)sizeof lista - 100) p += snprintf(lista + p, sizeof lista - p, "%s   INFRAÇÃO: %s\n", h, q);
            continue;
        }
        int32_t t1 = fim ? total : ev[i].t;
        if (t1 > total) t1 = total;
        if (t1 < t0) t1 = t0;
        if (t1 > t0) {
            int x0 = (int)((int64_t)t0 * W / total), x1 = (int)((int64_t)t1 * W / total);
            if (x1 <= x0) x1 = x0 + 1;
            lv_obj_t *r = lv_obj_create(s_jd_barra);
            lv_obj_remove_style_all(r);
            lv_obj_set_pos(r, x0, 0);
            lv_obj_set_size(r, x1 - x0, 44);
            lv_obj_set_style_bg_color(r, jd_cor(ativ), 0);
            lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
            lv_obj_clear_flag(r, LV_OBJ_FLAG_CLICKABLE);
            if (ativ >= 0) {
                char h0[8], h1[8], du[16], pos[40] = "";
                fmt_hora(h0, sizeof h0, d.inicio + t0);
                fmt_hora(h1, sizeof h1, d.inicio + t1);
                fmt_dur(du, sizeof du, t1 - t0);
                if (ev[i_ativ].lat != TEV_SEM_POS)   // onde parou ou de onde arrancou
                    snprintf(pos, sizeof pos, "   •   %.5f, %.5f", ev[i_ativ].lat / 1e6, ev[i_ativ].lon / 1e6);
                if (p < (int)sizeof lista - 120)
                    p += snprintf(lista + p, sizeof lista - p, "%s–%s   %s   %s%s\n", h0, h1, jd_nome(ativ), du, pos);
            }
        }
        if (fim) break;
        t0 = t1;
        ativ = ev[i].tipo;
        i_ativ = i;
    }
    if (n == 0)
        snprintf(lista, sizeof lista, "Esta jornada é de antes da versão 0.8.0: só há o resumo, sem as atividades.");
    else if (p > 0 && lista[p - 1] == '\n')
        lista[p - 1] = 0;
    lv_label_set_text(s_jd_lista, lista);
    lv_obj_scroll_to_y(s_jd_rol, 0, LV_ANIM_OFF);
    ir_para(s_jd, true);
}

static void jd_abrir_cb(lv_event_t *e) { abrir_jornada((int)(intptr_t)lv_event_get_user_data(e)); }

static void criar_jornada_tela(void)
{
    s_jd = tela_nova();
    botao_voltar(s_jd, voltar_taco_jd);
    s_jd_tit = rotulo(s_jd, &gb_font_24, COR_TEXTO, "");
    lv_obj_align(s_jd_tit, LV_ALIGN_TOP_LEFT, 186, 22);
    lv_obj_set_width(s_jd_tit, 460);
    lv_label_set_long_mode(s_jd_tit, LV_LABEL_LONG_DOT);
    s_jd_apagar = botao(s_jd, &gb_font_24, "Apagar", 130, 52, jd_apagar_cb);
    lv_obj_set_style_bg_color(s_jd_apagar, COR_CARTAO, 0);
    lv_obj_set_style_bg_color(s_jd_apagar, COR_VERMELHO, LV_STATE_PRESSED);
    lv_obj_set_style_text_color(lv_obj_get_child(s_jd_apagar, 0), COR_VERMELHO, 0);
    lv_obj_align(s_jd_apagar, LV_ALIGN_TOP_RIGHT, -16, 10);
    s_jd_rol = lista_rola(s_jd, 408);

    lv_obj_t *c = cartao_l(s_jd_rol, 116, "Linha do tempo");
    s_jd_barra = lv_obj_create(c);
    lv_obj_remove_style_all(s_jd_barra);
    lv_obj_set_size(s_jd_barra, 732, 44);
    lv_obj_set_pos(s_jd_barra, 0, 28);
    lv_obj_set_style_bg_color(s_jd_barra, lv_color_hex(0x2A323B), 0);
    lv_obj_set_style_bg_opa(s_jd_barra, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_jd_barra, 8, 0);
    lv_obj_set_style_clip_corner(s_jd_barra, true, 0);
    lv_obj_clear_flag(s_jd_barra, LV_OBJ_FLAG_SCROLLABLE);
    s_jd_ini = rotulo(c, &gb_font_18, COR_FRACO, "");
    lv_obj_set_pos(s_jd_ini, 0, 76);
    s_jd_fim = rotulo(c, &gb_font_18, COR_FRACO, "");
    lv_obj_align(s_jd_fim, LV_ALIGN_TOP_RIGHT, 0, 76);
    // legenda
    static const int leg[] = {TACO_CONDUCAO, TACO_PAUSA, TACO_MARTELO, TACO_CARGA};
    static const char *legt[] = {"Condução", "Pausa", "Martelo", "Carga"};
    for (int i = 0; i < 4; i++) {
        lv_obj_t *q = lv_obj_create(c);
        lv_obj_remove_style_all(q);
        lv_obj_set_size(q, 14, 14);
        lv_obj_set_pos(q, 110 + i * 130, 80);
        lv_obj_set_style_bg_color(q, jd_cor(leg[i]), 0);
        lv_obj_set_style_bg_opa(q, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(q, 3, 0);
        lv_obj_t *lt = rotulo(c, &gb_font_18, COR_FRACO, legt[i]);
        lv_obj_set_pos(lt, 130 + i * 130, 76);
    }

    c = cartao_l(s_jd_rol, 104, "Totais");
    s_jd_tot = rotulo(c, &gb_font_24, COR_TEXTO, "");
    lv_obj_set_width(s_jd_tot, 732);
    lv_label_set_long_mode(s_jd_tot, LV_LABEL_LONG_WRAP);
    lv_obj_align(s_jd_tot, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    c = cartao_l(s_jd_rol, 100, "O que fez");
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    s_jd_lista = rotulo(c, &gb_font_24, COR_TEXTO, "");
    lv_obj_set_width(s_jd_lista, 732);
    lv_label_set_long_mode(s_jd_lista, LV_LABEL_LONG_WRAP);
    lv_obj_set_pos(s_jd_lista, 0, 32);
}

static void criar_taco(void)
{
    s_taco = tela_nova();
    botao_voltar(s_taco, voltar_painel);
    lv_obj_t *tit = rotulo(s_taco, &gb_font_34, COR_TEXTO, "TacoGuard");
    lv_obj_align(tit, LV_ALIGN_TOP_MID, 40, 14);
    lv_obj_t *l = lista_rola(s_taco, 408);

    // estado e jornada
    lv_obj_t *c = cartao_l(l, 178, "Atividade");   // 0.8.3: mais alto, a linha da jornada já não fica por baixo dos botões
    s_tg_estado = rotulo(c, &gb_font_34, COR_TEXTO, "–");
    lv_obj_align(s_tg_estado, LV_ALIGN_TOP_LEFT, 0, 24);
    s_tg_tempo = rotulo(c, &gb_font_18, COR_FRACO, "");
    lv_obj_align(s_tg_tempo, LV_ALIGN_TOP_LEFT, 0, 66);
    s_tg_b_ini = botao(c, &gb_font_24, "Iniciar jornada", 250, 60, tg_ini_cb);
    lv_obj_set_style_bg_color(s_tg_b_ini, COR_DESTAQUE, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(s_tg_b_ini, 0), lv_color_hex(0x0E1114), 0);
    lv_obj_align(s_tg_b_ini, LV_ALIGN_TOP_RIGHT, 0, 4);
    s_tg_b_fim = botao(c, &gb_font_24, "Encerrar jornada", 250, 60, tg_fim_cb);
    lv_obj_align(s_tg_b_fim, LV_ALIGN_TOP_RIGHT, 0, 4);
    s_tg_b_reab = botao(c, &gb_font_18, "Reabrir a última", 250, 44, tg_reab_cb);
    lv_obj_align(s_tg_b_reab, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    static const char *ativ[] = {"Pausa", "Martelo", "Carga", ""};
    s_tg_ativ = matriz(c, ativ, 420, 44);
    lv_btnmatrix_set_btn_ctrl_all(s_tg_ativ, LV_BTNMATRIX_CTRL_CHECKABLE);
    lv_btnmatrix_set_one_checked(s_tg_ativ, true);
    lv_obj_set_style_text_font(s_tg_ativ, &gb_font_24, LV_PART_ITEMS);   // lê-se melhor ao sol
    lv_obj_set_style_text_color(s_tg_ativ, lv_color_black(), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_align(s_tg_ativ, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_add_event_cb(s_tg_ativ, tg_ativ_cb, LV_EVENT_VALUE_CHANGED, NULL);

    // pode conduzir
    c = cartao_l(l, 110, "Ainda pode conduzir");
    s_tg_pode = rotulo(c, &gb_font_56, COR_DESTAQUE, "–");
    lv_obj_align(s_tg_pode, LV_ALIGN_BOTTOM_LEFT, 0, 6);
    s_tg_pode_sub = rotulo(c, &gb_font_18, COR_FRACO, "");
    lv_obj_set_width(s_tg_pode_sub, 470);
    lv_label_set_long_mode(s_tg_pode_sub, LV_LABEL_LONG_WRAP);
    lv_obj_align(s_tg_pode_sub, LV_ALIGN_RIGHT_MID, 0, 8);

    // condução contínua
    c = cartao_l(l, 110, "Condução desde a última pausa (máx. 4h30)");
    s_tg_cont_tit = lv_obj_get_child(c, 0);
    s_tg_cont = rotulo(c, &gb_font_34, COR_TEXTO, "–");
    lv_obj_align(s_tg_cont, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    s_tg_cont_bar = barra(c, COR_DESTAQUE);
    lv_obj_align(s_tg_cont_bar, LV_ALIGN_TOP_RIGHT, 0, 30);
    s_tg_cont_sub = rotulo(c, &gb_font_18, COR_FRACO, "");
    lv_obj_set_width(s_tg_cont_sub, 560);
    lv_obj_set_style_text_align(s_tg_cont_sub, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(s_tg_cont_sub, LV_LABEL_LONG_DOT);
    lv_obj_align(s_tg_cont_sub, LV_ALIGN_BOTTOM_RIGHT, 0, 0);

    // hoje
    c = cartao_l(l, 110, "Condução hoje");
    s_tg_dia_tit = lv_obj_get_child(c, 0);
    s_tg_dia = rotulo(c, &gb_font_34, COR_TEXTO, "–");
    lv_obj_align(s_tg_dia, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    s_tg_dia_bar = barra(c, COR_DESTAQUE);
    lv_obj_align(s_tg_dia_bar, LV_ALIGN_TOP_RIGHT, 0, 30);
    s_tg_dia_sub = rotulo(c, &gb_font_18, COR_FRACO, "");
    lv_obj_set_width(s_tg_dia_sub, 560);
    lv_obj_set_style_text_align(s_tg_dia_sub, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(s_tg_dia_sub, LV_LABEL_LONG_DOT);
    lv_obj_align(s_tg_dia_sub, LV_ALIGN_BOTTOM_RIGHT, 0, 0);

    // amplitude
    c = cartao_l(l, 100, "Amplitude da jornada");
    lv_obj_set_height(c, LV_SIZE_CONTENT);   // o texto pode ocupar 2 linhas: o cartão cresce
    s_tg_amp = rotulo(c, &gb_font_24, COR_TEXTO, "–");
    lv_obj_set_width(s_tg_amp, 730);
    lv_label_set_long_mode(s_tg_amp, LV_LABEL_LONG_WRAP);
    lv_obj_set_pos(s_tg_amp, 0, 30);   // por baixo do título, nunca por cima

    // semana
    c = cartao_l(l, 130, "Semana (máx. 56 h)  •  duas semanas (máx. 90 h)");
    s_tg_sem_tit = lv_obj_get_child(c, 0);
    s_tg_sem = rotulo(c, &gb_font_24, COR_TEXTO, "–");
    lv_obj_align(s_tg_sem, LV_ALIGN_TOP_LEFT, 0, 32);
    s_tg_sem_bar = barra(c, lv_color_hex(0x4FA3F7));
    lv_obj_align(s_tg_sem_bar, LV_ALIGN_TOP_RIGHT, 0, 40);
    s_tg_2sem = rotulo(c, &gb_font_24, COR_TEXTO, "–");
    lv_obj_align(s_tg_2sem, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    s_tg_2sem_bar = barra(c, lv_color_hex(0x4FA3F7));
    lv_obj_align(s_tg_2sem_bar, LV_ALIGN_BOTTOM_RIGHT, 0, -6);

    // ponte Bluetooth do tacógrafo
    c = cartao_l(l, 280, "Ponte ESP32: tacógrafo por Bluetooth e Wi-Fi");
    s_tg_bt = rotulo(c, &gb_font_24, COR_FRACO, "Ponte não responde");
    lv_obj_set_width(s_tg_bt, 480);
    lv_label_set_long_mode(s_tg_bt, LV_LABEL_LONG_DOT);
    lv_obj_align(s_tg_bt, LV_ALIGN_TOP_LEFT, 0, 30);
    s_tg_bt_sub = rotulo(c, &gb_font_18, COR_FRACO, "");
    lv_obj_set_width(s_tg_bt_sub, 490);
    lv_label_set_long_mode(s_tg_bt_sub, LV_LABEL_LONG_WRAP);
    lv_obj_align(s_tg_bt_sub, LV_ALIGN_TOP_LEFT, 0, 66);
    lv_obj_t *bb = botao(c, &gb_font_18, "Escrever PIN", 220, 44, bt_pin_cb);
    lv_obj_align(bb, LV_ALIGN_TOP_RIGHT, 0, 0);
    bb = botao(c, &gb_font_18, "Procurar agora", 220, 44, bt_proc_cb);
    lv_obj_align(bb, LV_ALIGN_TOP_RIGHT, 0, 54);
    bb = botao(c, &gb_font_18, "Esquecer tacógrafo", 220, 44, bt_esq_cb);
    lv_obj_align(bb, LV_ALIGN_TOP_RIGHT, 0, 108);

    // infrações
    c = cartao_l(l, 84, "Infrações nesta jornada");
    s_tg_infr = rotulo(c, &gb_font_24, COR_TEXTO, "–");
    lv_obj_align(s_tg_infr, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    // histórico
    c = cartao_l(l, 100, "Jornadas  •  toque para ver o que fez");
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    s_tg_hist = lv_obj_create(c);
    lv_obj_remove_style_all(s_tg_hist);
    lv_obj_set_width(s_tg_hist, 732);
    lv_obj_set_height(s_tg_hist, LV_SIZE_CONTENT);
    lv_obj_set_pos(s_tg_hist, 0, 32);
    lv_obj_set_flex_flow(s_tg_hist, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_tg_hist, 8, 0);
    lv_obj_clear_flag(s_tg_hist, LV_OBJ_FLAG_SCROLLABLE);
    criar_jornada_tela();

    s_tg_nota = rotulo(l, &gb_font_18, COR_FRACO,
                            "Regulamento CE 561/2006. Pausa: 45 min ou 15 + 30 min. O tacógrafo do camião\n"
                            "é o registo oficial; o GuardBox só ajuda a acompanhar os tempos.");
    criar_pin_tela();
}

static void bar_val(lv_obj_t *b, int32_t v, int32_t max, lv_color_t normal)
{
    int x = max > 0 ? (int)((int64_t)v * 1000 / max) : 0;
    lv_bar_set_value(b, x > 1000 ? 1000 : x, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(b, v >= max ? COR_VERMELHO : (x > 900 ? COR_AMARELO : normal), LV_PART_INDICATOR);
}

// títulos que dependem das regras (Europa / Brasil)
static void taco_textos_regras(bool brasil)
{
    static int ant = -1;
    if (ant == (int)brasil) return;
    ant = brasil;
    lv_label_set_text(s_tg_cont_tit, brasil ? "Direção desde a última pausa (máx. 5h30)" : "Condução desde a última pausa (máx. 4h30)");
    lv_label_set_text(s_tg_dia_tit, brasil ? "Trabalho hoje: direção + martelo + carga (8 h + 2 h extra)" : "Condução hoje");
    lv_label_set_text(s_tg_sem_tit, brasil ? "Trabalho na semana (44 h, sem horas extra)" : "Semana (máx. 56 h)  •  duas semanas (máx. 90 h)");
    lv_label_set_text(s_tg_nota, brasil
        ? "Brasil: Lei 13.103/2015 e STF (ADI 5322). Faça também 1 h de refeição e 35 h de\n"
          "descanso semanal. O tacógrafo é o registo oficial; o GuardBox só ajuda."
        : "Regulamento CE 561/2006. Pausa: 45 min ou 15 + 30 min. O tacógrafo do camião\n"
          "é o registo oficial; o GuardBox só ajuda a acompanhar os tempos.");
    if (brasil) lv_obj_add_flag(s_tg_2sem_bar, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_clear_flag(s_tg_2sem_bar, LV_OBJ_FLAG_HIDDEN);
}

static void atualizar_taco_tela(const taco_info_t *t)
{
    char b[300], x[16], y[16], z[16];
    taco_textos_regras(t->brasil);
    lv_label_set_text(s_tg_estado, ativ_txt(t->atividade));
    lv_obj_set_style_text_color(s_tg_estado, ativ_cor(t->atividade), 0);
    if (!t->tem_hora) {
        lv_label_set_text(s_tg_tempo, "À espera da hora do GPS…");
    } else if (t->aberta) {
        fmt_hm(x, sizeof x, t->seg_atual);
        fmt_hora(y, sizeof y, t->inicio);
        snprintf(b, sizeof b, "há %s  •  jornada desde as %s  •  %.0f km", x, y, t->km_dia);
        lv_label_set_text(s_tg_tempo, b);
    } else if (t->fim_anterior) {
        fmt_hm(x, sizeof x, t->seg_atual);
        snprintf(b, sizeof b, "Descanso há %s", x);
        lv_label_set_text(s_tg_tempo, b);
    } else {
        lv_label_set_text(s_tg_tempo, "Toque em Iniciar jornada ao começar o dia");
    }
    if (t->aberta) {
        lv_obj_add_flag(s_tg_b_ini, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_tg_b_fim, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_tg_b_reab, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_clear_flag(s_tg_b_ini, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_tg_b_fim, LV_OBJ_FLAG_HIDDEN);
        if (t->pode_reabrir) lv_obj_clear_flag(s_tg_b_reab, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_tg_b_reab, LV_OBJ_FLAG_HIDDEN);
    }
    // botões de atividade: só com a jornada aberta e o camião parado
    if (t->aberta && t->parado) {
        lv_obj_clear_flag(s_tg_ativ, LV_OBJ_FLAG_HIDDEN);
        int sel = t->atividade == TACO_PAUSA ? 0 : t->atividade == TACO_CARGA ? 2 : 1;
        if (!lv_btnmatrix_has_btn_ctrl(s_tg_ativ, sel, LV_BTNMATRIX_CTRL_CHECKED))
            lv_btnmatrix_set_btn_ctrl(s_tg_ativ, sel, LV_BTNMATRIX_CTRL_CHECKED);
    } else {
        lv_obj_add_flag(s_tg_ativ, LV_OBJ_FLAG_HIDDEN);
    }

    fmt_hm(x, sizeof x, t->aberta ? t->pode_conduzir : 0);
    lv_label_set_text(s_tg_pode, t->aberta ? x : "–");
    lv_obj_set_style_text_color(s_tg_pode, t->pode_conduzir < 1800 ? (t->pode_conduzir <= 0 ? COR_VERMELHO : COR_AMARELO) : COR_DESTAQUE, 0);
    fmt_hm(x, sizeof x, t->falta_pausa);
    fmt_hm(y, sizeof y, t->lim_dia - t->usado_dia);
    fmt_hora(z, sizeof z, t->red_disp > 0 ? t->amp_fim15 : t->amp_fim13);
    snprintf(b, sizeof b, "Até à pausa: %s\nAté ao limite do dia (%dh): %s\nFim da amplitude: %s",
             x, (int)(t->lim_dia / 3600), y, t->aberta ? z : "–");
    lv_label_set_text(s_tg_pode_sub, b);

    fmt_hm(x, sizeof x, minuto_cima(t->cond_cont));
    lv_label_set_text(s_tg_cont, x);
    bar_val(s_tg_cont_bar, t->cond_cont, t->lim_cont, COR_DESTAQUE);
    if (t->brasil && t->cond_cont > 0 && t->pz_falta < 30 * 60)
        snprintf(b, sizeof b, "Pausa: %d min feitos, faltam %d min", (int)((30 * 60 - t->pz_falta) / 60), (int)((t->pz_falta + 59) / 60));
    else if (t->brasil) snprintf(b, sizeof b, "Pausa: 30 min (pode dividir)");
    else snprintf(b, sizeof b, "%s", t->split15 ? "1.ª parte da pausa (15 min) feita: faltam 30 min" : "Pausa: 45 min (ou 15 + 30)");
    lv_label_set_text(s_tg_cont_sub, b);

    fmt_hm(x, sizeof x, t->usado_dia);
    lv_label_set_text(s_tg_dia, x);
    bar_val(s_tg_dia_bar, t->usado_dia, t->lim_dia, COR_DESTAQUE);
    fmt_hm(y, sizeof y, t->trab_dia);
    fmt_hm(z, sizeof z, t->pausa_dia);
    if (t->brasil) {
        fmt_hm(x, sizeof x, t->cond_dia);
        snprintf(b, sizeof b, "direção %s  •  martelo/carga %s  •  pausas %s", x, y, z);
    } else snprintf(b, sizeof b, "martelo %s  •  pausas %s  •  10 h extra: %d", y, z, t->ext_disp);
    lv_label_set_text(s_tg_dia_sub, b);

    if (t->aberta) {
        char i[8], a13[8], a15[8];
        fmt_hora(i, sizeof i, t->inicio);
        fmt_hora(a13, sizeof a13, t->amp_fim13);
        fmt_hora(a15, sizeof a15, t->amp_fim15);
        fmt_hm(x, sizeof x, (int32_t)(t->agora - t->inicio));
        if (t->brasil) snprintf(b, sizeof b, "Início %s  •  %s de jornada  •  parar até às %s para ter 11 h de descanso", i, x, a13);
        else snprintf(b, sizeof b, "Início %s  •  %s de jornada  •  13 h às %s  •  15 h às %s (reduzidos: %d)",
                 i, x, a13, a15, t->red_disp);
    } else {
        if (t->brasil) snprintf(b, sizeof b, "Jornada fechada  •  descanso: 11 h seguidas");
        else snprintf(b, sizeof b, "Jornada fechada  •  descansos reduzidos disponíveis: %d", t->red_disp);
    }
    lv_label_set_text(s_tg_amp, b);

    fmt_hm(x, sizeof x, t->brasil ? t->semana_trab : t->semana_cond);
    snprintf(b, sizeof b, "Semana: %s", x);
    lv_label_set_text(s_tg_sem, b);
    bar_val(s_tg_sem_bar, t->brasil ? t->semana_trab : t->semana_cond, (t->brasil ? 44 : 56) * 3600, lv_color_hex(0x4FA3F7));
    fmt_hm(x, sizeof x, t->brasil ? t->semana_cond : t->duas_semanas_cond);
    snprintf(b, sizeof b, t->brasil ? "Só direção: %s" : "Duas semanas: %s", x);
    lv_label_set_text(s_tg_2sem, b);
    bar_val(s_tg_2sem_bar, t->duas_semanas_cond, 90 * 3600, lv_color_hex(0x4FA3F7));

    snprintf(b, sizeof b, "Velocidade: %d  •  Sem pausa: %d  •  %s: %d", t->infr_vel, t->infr_cont,
             t->brasil ? "Mais de 10 h" : "Condução diária", t->infr_dia);
    lv_label_set_text(s_tg_infr, b);
    lv_obj_set_style_text_color(s_tg_infr, (t->infr_vel + t->infr_cont + t->infr_dia) ? COR_VERMELHO : COR_TEXTO, 0);

    static int64_t ult_hist = -1;
    taco_dia_t h[8];
    int n = taco_historico(h, 8);
    int64_t marca = (n ? h[0].fim + n : 0) * 2 + (t->aberta ? 1 : 0) + (t->aberta ? t->inicio * 4 : 0);
    if (marca != ult_hist) {
        ult_hist = marca;
        lv_obj_clean(s_tg_hist);
        char hb[160];
        if (t->aberta) {
            char a[8];
            fmt_hora(a, sizeof a, t->inicio);
            snprintf(hb, sizeof hb, "Jornada atual  •  desde %s  •  ver até agora", a);
            lv_obj_t *bt = botao(s_tg_hist, &gb_font_18, hb, 732, 48, jd_abrir_cb);
            lv_obj_remove_event_cb(bt, jd_abrir_cb);
            lv_obj_add_event_cb(bt, jd_abrir_cb, LV_EVENT_CLICKED, (void *)(intptr_t)-1);
            lv_obj_set_style_text_color(lv_obj_get_child(bt, 0), COR_DESTAQUE, 0);
        }
        for (int i = 0; i < n; i++) {
            int ds, dia, mes;
            data_local(h[i].inicio, &ds, &dia, &mes);
            char a[8], f[8], cnd[16];
            fmt_hora(a, sizeof a, h[i].inicio);
            fmt_hora(f, sizeof f, h[i].fim);
            fmt_hm(cnd, sizeof cnd, h[i].cond);
            snprintf(hb, sizeof hb, "%s %d/%02d   %s–%s   •   condução %s   •   %.0f km%s",
                     s_dsem[ds], dia, mes, a, f, cnd, h[i].km, h[i].infr ? "   •   infrações" : "");
            lv_obj_t *bt = botao(s_tg_hist, &gb_font_18, hb, 732, 48, jd_abrir_cb);
            lv_obj_remove_event_cb(bt, jd_abrir_cb);
            lv_obj_add_event_cb(bt, jd_abrir_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
            lv_obj_t *lb = lv_obj_get_child(bt, 0);
            lv_obj_align(lb, LV_ALIGN_LEFT_MID, 14, 0);
            if (h[i].infr) lv_obj_set_style_text_color(lb, COR_VERMELHO, 0);
        }
        if (!t->aberta && n == 0) {
            lv_obj_t *l = rotulo(s_tg_hist, &gb_font_18, COR_FRACO, "Ainda não há jornadas");
            (void)l;
        }
    }
}

// ---------------------------------------------------------------- tela SpeedGuard
static lv_obj_t *s_rg_pn[3], *s_rg_tab[3], *s_rg_lim, *s_rg_msg, *s_rg_parks, *s_rg_base;
static lv_obj_t *s_rg_parks_tit;   // "à frente" a andar, "mais próximos" parado
static int s_rg_limite = 90;
static int64_t s_rg_msg_ate;

static void rg_tab(int i)
{
    for (int k = 0; k < 3; k++) {
        if (k == i) lv_obj_clear_flag(s_rg_pn[k], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_rg_pn[k], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_color(s_rg_tab[k], k == i ? COR_DESTAQUE : lv_color_hex(0x2A323B), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(s_rg_tab[k], 0), k == i ? lv_color_hex(0x0E1114) : COR_TEXTO, 0);
    }
}
static void rg_tab0(lv_event_t *e) { (void)e; rg_tab(0); }
static void rg_tab1(lv_event_t *e) { (void)e; rg_tab(1); }
static void rg_tab2(lv_event_t *e) { (void)e; rg_tab(2); }

static void rg_aviso(const char *t)
{
    lv_label_set_text(s_rg_msg, t);
    s_rg_msg_ate = esp_timer_get_time() + 4000000;
}

static void rg_lim_cb(lv_event_t *e)
{
    lv_obj_t *bm = lv_event_get_target(e);
    uint16_t id = lv_btnmatrix_get_selected_btn(bm);
    static const int v[] = {50, 60, 70, 80, 90, 100, 110, 120, 130};
    if (id < 9) s_rg_limite = v[id];
}

static void rg_reportar_cb(lv_event_t *e)
{
    lv_obj_t *bm = lv_event_get_target(e);
    uint16_t id = lv_btnmatrix_get_selected_btn(bm);
    radar_tipo_t t = (radar_tipo_t)(uintptr_t)lv_event_get_user_data(e) + id;
    if (t >= RT_N) return;
    char b[96];
    if (radar_reportar(t, RT_E_AVISO(t) ? 0 : s_rg_limite)) {
        if (RT_E_AVISO(t)) snprintf(b, sizeof b, "%s reportado aqui. Obrigado!", radar_tipo_txt[t]);
        else snprintf(b, sizeof b, "%s (%d km/h) reportado aqui. Obrigado!", radar_tipo_txt[t], s_rg_limite);
    } else {
        snprintf(b, sizeof b, "Sem posição do GPS: não deu para reportar");
    }
    rg_aviso(b);
}

// ---- adicionar park
static lv_obj_t *s_pk_nome, *s_pk_tipo, *s_pk_flags;

static void pk_guardar(lv_event_t *e)
{
    (void)e;
    int tipo = 0;
    for (int i = 0; i < 3; i++) if (lv_btnmatrix_has_btn_ctrl(s_pk_tipo, i, LV_BTNMATRIX_CTRL_CHECKED)) tipo = i;
    uint8_t fl = 0;
    if (lv_btnmatrix_has_btn_ctrl(s_pk_flags, 0, LV_BTNMATRIX_CTRL_CHECKED)) fl |= PK_DUCHE;
    if (lv_btnmatrix_has_btn_ctrl(s_pk_flags, 1, LV_BTNMATRIX_CTRL_CHECKED)) fl |= PK_SEGURO;
    if (lv_btnmatrix_has_btn_ctrl(s_pk_flags, 2, LV_BTNMATRIX_CTRL_CHECKED)) fl |= PK_RESTAUR;
    if (tipo == 1) fl |= PK_COMBUST;
    bool ok = radar_adicionar_park(lv_textarea_get_text(s_pk_nome), tipo, fl);
    ir_para(s_radar, false);
    rg_tab(1);
    rg_aviso(ok ? "Park guardado aqui" : "Sem posição do GPS: park não guardado");
}

static void pk_abrir(lv_event_t *e)
{
    (void)e;
    lv_textarea_set_text(s_pk_nome, "");
    ir_para(s_park_tela, true);
}

static void criar_park_tela(void)
{
    s_park_tela = tela_nova();
    botao_voltar(s_park_tela, voltar_radar);
    lv_obj_t *t = rotulo(s_park_tela, &gb_font_24, COR_TEXTO, "Adicionar park aqui");
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 186, 22);
    lv_obj_t *ok = botao(s_park_tela, &gb_font_24, "Guardar", 150, 52, pk_guardar);
    lv_obj_set_style_bg_color(ok, COR_DESTAQUE, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(ok, 0), lv_color_hex(0x0E1114), 0);
    lv_obj_align(ok, LV_ALIGN_TOP_RIGHT, -16, 10);
    s_pk_nome = lv_textarea_create(s_park_tela);
    lv_textarea_set_one_line(s_pk_nome, true);
    lv_textarea_set_max_length(s_pk_nome, 38);
    lv_textarea_set_placeholder_text(s_pk_nome, "Nome (vazio = Park 1, Park 2…)");
    lv_obj_set_size(s_pk_nome, 330, 52);
    lv_obj_align(s_pk_nome, LV_ALIGN_TOP_LEFT, 16, 72);
    lv_obj_set_style_text_font(s_pk_nome, &gb_font_18, 0);
    lv_obj_set_style_bg_color(s_pk_nome, COR_CARTAO, 0);
    lv_obj_set_style_text_color(s_pk_nome, COR_TEXTO, 0);
    lv_obj_set_style_border_color(s_pk_nome, COR_DESTAQUE, 0);
    static const char *tipos[] = {"Park", "Posto", "Área", ""};
    s_pk_tipo = matriz(s_park_tela, tipos, 200, 52);
    lv_btnmatrix_set_btn_ctrl_all(s_pk_tipo, LV_BTNMATRIX_CTRL_CHECKABLE);
    lv_btnmatrix_set_one_checked(s_pk_tipo, true);
    lv_btnmatrix_set_btn_ctrl(s_pk_tipo, 0, LV_BTNMATRIX_CTRL_CHECKED);
    lv_obj_align(s_pk_tipo, LV_ALIGN_TOP_LEFT, 356, 72);
    static const char *fl[] = {"Duche", "Seguro", "Restaurante", ""};
    s_pk_flags = matriz(s_park_tela, fl, 222, 52);
    lv_btnmatrix_set_btn_ctrl_all(s_pk_flags, LV_BTNMATRIX_CTRL_CHECKABLE);
    lv_obj_align(s_pk_flags, LV_ALIGN_TOP_RIGHT, -16, 72);
    lv_obj_t *kb = lv_keyboard_create(s_park_tela);
    lv_obj_set_size(kb, 800, 340);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_text_font(kb, &lv_font_montserrat_20, 0);
    lv_keyboard_set_textarea(kb, s_pk_nome);
    lv_obj_add_event_cb(kb, pk_guardar, LV_EVENT_READY, NULL);
}

static lv_obj_t *painel_vazio(lv_obj_t *tela)
{
    lv_obj_t *p = lv_obj_create(tela);
    lv_obj_remove_style_all(p);
    lv_obj_set_size(p, 784, 362);
    lv_obj_align(p, LV_ALIGN_BOTTOM_MID, 0, -4);
    lv_obj_set_style_pad_left(p, 12, 0);
    return p;
}

static void criar_radar(void)
{
    s_radar = tela_nova();
    botao_voltar(s_radar, voltar_painel);
    static const char *tabs[] = {"Reportar", "Parks", "Base"};
    static lv_event_cb_t tcb[] = {rg_tab0, rg_tab1, rg_tab2};
    for (int i = 0; i < 3; i++) {
        s_rg_tab[i] = botao(s_radar, &gb_font_24, tabs[i], 160, 52, tcb[i]);
        lv_obj_align(s_rg_tab[i], LV_ALIGN_TOP_RIGHT, -16 - (2 - i) * 170, 10);
    }

    // --- Reportar
    lv_obj_t *p = s_rg_pn[0] = painel_vazio(s_radar);
    lv_obj_t *t = rotulo(p, &gb_font_18, COR_FRACO, "Limite do radar (km/h)");
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);
    static const char *lims[] = {"50", "60", "70", "80", "90", "100", "110", "120", "130", ""};
    s_rg_lim = matriz(p, lims, 760, 56);
    lv_btnmatrix_set_btn_ctrl_all(s_rg_lim, LV_BTNMATRIX_CTRL_CHECKABLE);
    lv_btnmatrix_set_one_checked(s_rg_lim, true);
    lv_btnmatrix_set_btn_ctrl(s_rg_lim, 4, LV_BTNMATRIX_CTRL_CHECKED);
    lv_obj_set_style_text_font(s_rg_lim, &gb_font_24, LV_PART_ITEMS);
    lv_obj_align(s_rg_lim, LV_ALIGN_TOP_LEFT, 0, 26);
    lv_obj_add_event_cb(s_rg_lim, rg_lim_cb, LV_EVENT_VALUE_CHANGED, NULL);

    t = rotulo(p, &gb_font_18, COR_FRACO, "Radar aqui (toque para reportar)");
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 96);
    static const char *rads[] = {"Radar fixo", "Radar móvel", "Vel. média", "Semáforo", ""};
    lv_obj_t *br = matriz(p, rads, 760, 74);
    lv_obj_set_style_text_font(br, &gb_font_24, LV_PART_ITEMS);
    lv_obj_align(br, LV_ALIGN_TOP_LEFT, 0, 122);
    lv_obj_add_event_cb(br, rg_reportar_cb, LV_EVENT_VALUE_CHANGED, (void *)(uintptr_t)RT_FIXO);

    t = rotulo(p, &gb_font_18, COR_FRACO, "Aviso aqui (some sozinho em 6 h)");
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 208);
    static const char *avs[] = {"Polícia", "Acidente", "Fila", "Obra", "Perigo", ""};
    lv_obj_t *ba = matriz(p, avs, 760, 74);
    lv_obj_set_style_text_font(ba, &gb_font_24, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(ba, lv_color_hex(0x3A2F1E), LV_PART_ITEMS);
    lv_obj_align(ba, LV_ALIGN_TOP_LEFT, 0, 234);
    lv_obj_add_event_cb(ba, rg_reportar_cb, LV_EVENT_VALUE_CHANGED, (void *)(uintptr_t)RT_POLICIA);

    s_rg_msg = rotulo(p, &gb_font_24, COR_DESTAQUE, "");
    lv_obj_align(s_rg_msg, LV_ALIGN_TOP_LEFT, 0, 322);

    // --- Parks
    p = s_rg_pn[1] = painel_vazio(s_radar);
    lv_obj_t *add = botao(p, &gb_font_24, "+ Adicionar park aqui", 330, 56, pk_abrir);
    lv_obj_align(add, LV_ALIGN_TOP_RIGHT, -12, 0);
    t = s_rg_parks_tit = rotulo(p, &gb_font_18, COR_FRACO, "Parks mais próximos");
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 18);
    s_rg_parks = lv_obj_create(p);
    lv_obj_remove_style_all(s_rg_parks);
    lv_obj_set_size(s_rg_parks, 772, 296);
    lv_obj_align(s_rg_parks, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_flex_flow(s_rg_parks, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_rg_parks, 8, 0);
    lv_obj_set_scroll_dir(s_rg_parks, LV_DIR_VER);

    // --- Base
    p = s_rg_pn[2] = painel_vazio(s_radar);
    s_rg_base = rotulo(p, &gb_font_24, COR_TEXTO, "");
    lv_obj_set_width(s_rg_base, 760);
    lv_label_set_long_mode(s_rg_base, LV_LABEL_LONG_WRAP);
    lv_obj_align(s_rg_base, LV_ALIGN_TOP_LEFT, 0, 0);

    rg_tab(0);
    criar_park_tela();
}

static void atualizar_parks_lista(void)
{
    bool frente = radar_parks_a_frente();
    lv_label_set_text(s_rg_parks_tit, frente ? "Parks à frente, no seu sentido" : "Parks mais próximos");
    static park_frente_t pk[10];
    static char marca_ant[64] = "";
    int n = radar_parks(pk, 10);
    // só refaz a lista quando muda (evita piscar)
    char marca[64];
    snprintf(marca, sizeof marca, "%d|%d|%s|%.0f", frente, n, n ? pk[0].nome : "", n ? pk[0].dist_km * 10 : 0);
    if (!strcmp(marca, marca_ant) && n) {
        // atualiza só as distâncias
        for (int i = 0; i < n && i < (int)lv_obj_get_child_cnt(s_rg_parks); i++) {
            lv_obj_t *c = lv_obj_get_child(s_rg_parks, i);
            char b[16];
            snprintf(b, sizeof b, "%.1f km", pk[i].dist_km);
            lv_label_set_text(lv_obj_get_child(c, 1), b);
        }
        return;
    }
    strcpy(marca_ant, marca);
    lv_obj_clean(s_rg_parks);
    if (n == 0) {
        rotulo(s_rg_parks, &gb_font_24, COR_FRACO, frente ? "Sem parks à frente (ou sem base carregada)" : "Sem parks perto (ou sem GPS / base)");
        return;
    }
    for (int i = 0; i < n; i++) {
        lv_obj_t *c = cartao(s_rg_parks, 0, 0, 760, 74);
        lv_obj_set_style_pad_all(c, 10, 0);
        lv_obj_t *nm = rotulo(c, &gb_font_24, (pk[i].flags & PK_MEU) ? COR_DESTAQUE : COR_TEXTO, pk[i].nome);
        lv_obj_set_width(nm, 560);
        lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
        lv_obj_align(nm, LV_ALIGN_TOP_LEFT, 0, 0);
        char b[96];
        snprintf(b, sizeof b, "%.1f km", pk[i].dist_km);
        lv_obj_t *d = rotulo(c, &gb_font_34, COR_DESTAQUE, b);
        lv_obj_align(d, LV_ALIGN_RIGHT_MID, 0, 0);
        snprintf(b, sizeof b, "%s%s%s%s%s%s%s", (pk[i].flags & PK_MEU) ? "o meu park  " : "",
                 (pk[i].flags & PK_COMUNID) ? "motoristas  " : "",
                 (pk[i].flags & PK_WC) ? "WC  " : "", (pk[i].flags & PK_DUCHE) ? "duche  " : "",
                 (pk[i].flags & PK_COMBUST) ? "combustível  " : "", (pk[i].flags & PK_RESTAUR) ? "restaurante  " : "",
                 (pk[i].flags & PK_SEGURO) ? "pago/seguro" : "");
        lv_obj_t *f = rotulo(c, &gb_font_18, COR_FRACO, b);
        lv_obj_align(f, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    }
}

// ---------------------------------------------------------------- sobreposições (por cima de qualquer tela)
static lv_obj_t *s_al, *s_al_tipo, *s_al_dist, *s_al_lim, *s_al_lim_txt;
static lv_obj_t *s_pa, *s_pa_txt;          // camião parado: escolher atividade
static lv_obj_t *s_pi;                     // jornada fechada a andar
static lv_obj_t *s_pq;                     // radar móvel ainda está lá?
static int64_t s_pa_fechado = -1;          // paragem cujo cartão já foi respondido
static int64_t s_pi_ate = 0;

static lv_obj_t *caixa_topo(int w, int h, lv_color_t borda)
{
    lv_obj_t *c = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, w, h);
    lv_obj_set_style_bg_color(c, COR_CARTAO, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(c, borda, 0);
    lv_obj_set_style_border_width(c, 3, 0);
    lv_obj_set_style_radius(c, 18, 0);
    lv_obj_set_style_pad_all(c, 14, 0);
    lv_obj_set_style_shadow_width(c, 30, 0);
    lv_obj_set_style_shadow_color(c, lv_color_black(), 0);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN);
    return c;
}

static void pa_escolha(lv_event_t *e)
{
    taco_ativ_t a = (taco_ativ_t)(uintptr_t)lv_event_get_user_data(e);
    taco_definir_atividade(a);
    taco_info_t t;
    taco_info(&t);
    s_pa_fechado = t.parado_desde;
    lv_obj_add_flag(s_pa, LV_OBJ_FLAG_HIDDEN);
}

static void pi_iniciar(lv_event_t *e) { (void)e; taco_iniciar_jornada(); lv_obj_add_flag(s_pi, LV_OBJ_FLAG_HIDDEN); }
static void pi_nao(lv_event_t *e) { (void)e; s_pi_ate = esp_timer_get_time() + 30LL * 60 * 1000000; lv_obj_add_flag(s_pi, LV_OBJ_FLAG_HIDDEN); }
static void pq_sim(lv_event_t *e) { (void)e; radar_responder(true); lv_obj_add_flag(s_pq, LV_OBJ_FLAG_HIDDEN); }
static void pq_nao(lv_event_t *e) { (void)e; radar_responder(false); lv_obj_add_flag(s_pq, LV_OBJ_FLAG_HIDDEN); }

static lv_obj_t *botao_cb(lv_obj_t *pai, const char *txt, int w, int h, lv_event_cb_t cb, uintptr_t dado)
{
    lv_obj_t *b = botao(pai, &gb_font_24, txt, w, h, cb);
    lv_obj_remove_event_cb(b, cb);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)dado);
    return b;
}

static void criar_sobreposicoes(void)
{
    // alerta de radar (em cima, ao centro)
    s_al = caixa_topo(560, 120, COR_VERMELHO);
    lv_obj_align(s_al, LV_ALIGN_TOP_MID, 0, 6);
    lv_obj_set_style_bg_color(s_al, lv_color_hex(0x2A1416), 0);
    lv_obj_clear_flag(s_al, LV_OBJ_FLAG_CLICKABLE);
    s_al_tipo = rotulo(s_al, &gb_font_24, COR_TEXTO, "");
    lv_obj_align(s_al_tipo, LV_ALIGN_TOP_LEFT, 0, 0);
    s_al_dist = rotulo(s_al, &gb_font_56, COR_TEXTO, "");
    lv_obj_align(s_al_dist, LV_ALIGN_BOTTOM_LEFT, 0, 8);
    s_al_lim = lv_obj_create(s_al);
    lv_obj_remove_style_all(s_al_lim);
    lv_obj_set_size(s_al_lim, 90, 90);
    lv_obj_align(s_al_lim, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_style_radius(s_al_lim, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_al_lim, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(s_al_lim, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_al_lim, COR_VERMELHO, 0);
    lv_obj_set_style_border_width(s_al_lim, 10, 0);
    s_al_lim_txt = rotulo(s_al_lim, &gb_font_34, lv_color_hex(0x111111), "");
    lv_obj_center(s_al_lim_txt);

    // camião parado (em baixo, à direita)
    s_pa = caixa_topo(520, 150, COR_AMARELO);
    lv_obj_align(s_pa, LV_ALIGN_BOTTOM_RIGHT, -10, -10);
    s_pa_txt = rotulo(s_pa, &gb_font_24, COR_TEXTO, "Camião parado: em martelo");
    lv_obj_align(s_pa_txt, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_t *b = botao_cb(s_pa, "Pausa", 150, 64, pa_escolha, TACO_PAUSA);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x2B5C8A), 0);
    lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    b = botao_cb(s_pa, "Martelo", 150, 64, pa_escolha, TACO_MARTELO);
    lv_obj_align(b, LV_ALIGN_BOTTOM_MID, 0, 0);
    b = botao_cb(s_pa, "Carga", 150, 64, pa_escolha, TACO_CARGA);
    lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, 0, 0);

    // a andar com a jornada fechada
    s_pi = caixa_topo(520, 150, COR_DESTAQUE);
    lv_obj_align(s_pi, LV_ALIGN_BOTTOM_RIGHT, -10, -10);
    lv_obj_t *t = rotulo(s_pi, &gb_font_24, COR_TEXTO, "A andar com a jornada fechada.\nIniciar a jornada?");
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);
    b = botao_cb(s_pi, "Agora não", 200, 60, pi_nao, 0);
    lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    b = botao_cb(s_pi, "Iniciar", 200, 60, pi_iniciar, 0);
    lv_obj_set_style_bg_color(b, COR_DESTAQUE, 0);
    lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, 0, 0);

    // radar móvel: ainda está lá?
    s_pq = caixa_topo(520, 150, COR_AMARELO);
    lv_obj_align(s_pq, LV_ALIGN_BOTTOM_LEFT, 10, -10);
    t = rotulo(s_pq, &gb_font_24, COR_TEXTO, "Radar móvel: ainda está lá?");
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);
    b = botao_cb(s_pq, "Não", 200, 64, pq_nao, 0);
    lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    b = botao_cb(s_pq, "Sim", 200, 64, pq_sim, 0);
    lv_obj_set_style_bg_color(b, COR_DESTAQUE, 0);
    lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
}

static void mostrar(lv_obj_t *o, bool v)
{
    if (v) lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

// ---------------------------------------------------------------- configurações: som e comunidade
static lv_obj_t *s_cfg_sd;

static void aviso_cb(lv_event_t *e)
{
    uint16_t id = lv_btnmatrix_get_selected_btn(lv_event_get_target(e));
    if (id > 2) return;
    g_cfg.aviso_modo = id;
    config_guardar();
    if (id == AVISO_VOZ) audio_falar1("avisos_voz_ligados");
    else audio_bip();
}
static void voz_cb(lv_event_t *e)
{
    uint16_t id = lv_btnmatrix_get_selected_btn(lv_event_get_target(e));
    if (id > 1) return;
    g_cfg.voz = id;
    config_guardar();
    audio_falar1("avisos_voz_ligados");
}
static void com_cb(lv_event_t *e)
{
    uint16_t id = lv_btnmatrix_get_selected_btn(lv_event_get_target(e));
    if (id > 1) return;
    g_cfg.comunidade = id == 0;
    config_guardar();
}
static lv_obj_t *s_cfg_vol;
static void vol_cb(lv_event_t *e)
{
    g_cfg.volume = lv_slider_get_value(lv_event_get_target(e));
    char b[8];
    snprintf(b, sizeof b, "%d%%", g_cfg.volume);
    lv_label_set_text(s_cfg_vol, b);
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) { config_guardar(); audio_bip(); }
}
static void testar_cb(lv_event_t *e)
{
    (void)e;
    const char *p[] = {"radar_fixo", "a_1000_metros", "limite_90"};
    audio_falar(p, 3);
}

static lv_obj_t *escolha(lv_obj_t *c, const char **mapa, int sel, int w, lv_event_cb_t cb)
{
    lv_obj_t *bm = matriz(c, mapa, w, 60);
    lv_btnmatrix_set_btn_ctrl_all(bm, LV_BTNMATRIX_CTRL_CHECKABLE);
    lv_btnmatrix_set_one_checked(bm, true);
    lv_btnmatrix_set_btn_ctrl(bm, sel, LV_BTNMATRIX_CTRL_CHECKED);
    lv_obj_align(bm, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_event_cb(bm, cb, LV_EVENT_VALUE_CHANGED, NULL);
    return bm;
}

static void criar_config_extra(lv_obj_t *lista)
{
    static const char *av[] = {"Voz", "Bipe", "Mudo", ""};
    lv_obj_t *c = linha(lista, 92, "Avisos", "Radares, velocidade e TacoGuard");
    escolha(c, av, g_cfg.aviso_modo, 360, aviso_cb);

    static const char *vz[] = {"Feminina", "Masculina", ""};
    c = linha(lista, 92, "Voz", "Gravada no cartão SD");
    escolha(c, vz, g_cfg.voz, 300, voz_cb);

    c = linha(lista, 80, "Volume", NULL);
    lv_obj_t *sl = lv_slider_create(c);
    lv_obj_set_size(sl, 260, 20);
    lv_obj_align(sl, LV_ALIGN_RIGHT_MID, -210, 0);
    lv_slider_set_range(sl, 0, 100);
    lv_slider_set_value(sl, g_cfg.volume, LV_ANIM_OFF);
    lv_obj_set_ext_click_area(sl, 24);
    lv_obj_set_style_bg_color(sl, lv_color_hex(0x2A323B), LV_PART_MAIN);
    lv_obj_set_style_bg_color(sl, COR_DESTAQUE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(sl, COR_TEXTO, LV_PART_KNOB);
    lv_obj_set_style_pad_all(sl, 8, LV_PART_KNOB);
    lv_obj_add_event_cb(sl, vol_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(sl, vol_cb, LV_EVENT_RELEASED, NULL);
    s_cfg_vol = rotulo(c, &gb_font_24, COR_DESTAQUE, "");
    lv_obj_align(s_cfg_vol, LV_ALIGN_RIGHT_MID, -136, 0);
    char b[8];
    snprintf(b, sizeof b, "%d%%", g_cfg.volume);
    lv_label_set_text(s_cfg_vol, b);
    lv_obj_t *bt = botao(c, &gb_font_24, "Testar", 120, 56, testar_cb);
    lv_obj_align(bt, LV_ALIGN_RIGHT_MID, 0, 0);

    static const char *cm[] = {"Ligada", "Desligada", ""};
    c = linha(lista, 92, "Comunidade SpeedGuard", "Partilhar reportes e parks");
    escolha(c, cm, g_cfg.comunidade ? 0 : 1, 300, com_cb);

    c = linha(lista, 100, "Cartão SD", " ");
    s_cfg_sd = lv_obj_get_child(c, 1);
    lv_obj_set_width(s_cfg_sd, 720);
    lv_label_set_long_mode(s_cfg_sd, LV_LABEL_LONG_DOT);
}

// ---------------------------------------------------------------- atualização (2x por segundo)
static void atualizar_extra(lv_timer_t *tm)
{
    (void)tm;
    char b[448], x[16];
    taco_info_t t;
    taco_info(&t);
    lv_obj_t *ativa = lv_scr_act();

    // cartão TacoGuard no painel
    if (!t.aberta) {
        lv_label_set_text(s_pn_taco_val, "Jornada fechada");
        lv_obj_set_style_text_color(s_pn_taco_val, COR_FRACO, 0);
        lv_label_set_text(s_pn_taco_tit, "TacoGuard  •  abrir");
    } else {
        fmt_hm(x, sizeof x, t.pode_conduzir);
        // "Carga / descarga" não cabe no cartão com o tempo: aqui fica só "Carga"
        snprintf(b, sizeof b, "%s  •  %s", t.atividade == TACO_CARGA ? "Carga" : ativ_txt(t.atividade), x);
        lv_label_set_text(s_pn_taco_val, b);
        lv_obj_set_style_text_color(s_pn_taco_val, ativ_cor(t.atividade), 0);
        fmt_hm(x, sizeof x, t.falta_pausa);
        snprintf(b, sizeof b, "TacoGuard  •  pausa %s", x);
        lv_label_set_text(s_pn_taco_tit, b);
    }
    // com o tacógrafo ligado pela ponte, o título mostra o que ele diz
    {
        int ta = ponte_tacho_atividade();
        if (ta >= 0) {
            tacho_hm(x, sizeof x, 0xF923);
            snprintf(b, sizeof b, "Tacóg.: %s  •  %s", tacho_ativ_txt(ta), x);
            lv_label_set_text(s_pn_taco_tit, b);
        }
    }
    if (ativa == s_taco) atualizar_taco_tela(&t);
    fuso_automatico();
    atualizar_circulo(&t);
    atualizar_rodape(&t);
    atualizar_amplitude(&t);

    // ponte Bluetooth: estado no TacoGuard e PIN pedido pelo tacógrafo
    {
        ponte_info_t pi;
        ponte_info(&pi);
        if (ativa == s_taco) atualizar_ponte_tela(&pi);
        static bool pin_aberto = false;
        if (pi.pede_pin && !pin_aberto && ativa != s_pin_tela) {
            pin_aberto = true;
            audio_bip();
            abrir_pin();
        }
        if (!pi.pede_pin) pin_aberto = false;
    }

    // cartão SpeedGuard no painel: próximo park
    static int conta = 0;
    if ((conta++ % 4) == 0) {
        park_frente_t pk[1];
        if (radar_parks(pk, 1) == 1) {
            // a distância vai no título, para o nome ter o cartão todo
            snprintf(b, sizeof b, "SpeedGuard  •  %.1f km", pk[0].dist_km);
            lv_label_set_text(s_pn_rad_tit, b);
            lv_label_set_text(s_pn_rad_val, pk[0].nome);
        } else {
            radar_base_t rb;
            radar_base(&rb);
            lv_label_set_text(s_pn_rad_tit, "SpeedGuard  •  park");
            lv_label_set_text(s_pn_rad_val, !(rb.radares || rb.parks) ? rb.origem : radar_parks_a_frente() ? "Sem parks à frente" : "Sem parks perto");
        }
        if (ativa == s_radar && !lv_obj_has_flag(s_rg_pn[1], LV_OBJ_FLAG_HIDDEN)) atualizar_parks_lista();
        if (ativa == s_radar && !lv_obj_has_flag(s_rg_pn[2], LV_OBJ_FLAG_HIDDEN)) {
            radar_base_t rb;
            radar_base(&rb);
            char net[32];
            if (rb.net == 200) snprintf(net, sizeof net, "ok");
            else if (rb.net == 0) snprintf(net, sizeof net, "ainda sem pedidos");
            else if (rb.net < 0) snprintf(net, sizeof net, "sem resposta");
            else snprintf(net, sizeof net, "erro %d", rb.net);
            snprintf(b, sizeof b,
                     "%s\n\nRadares perto: %d\nAvisos da comunidade: %d\nParks perto: %d\nPedaços da base: %d\n"
                     "Reportes à espera de Wi-Fi: %d\nInternet: %s\n\nVozes: %s",
                     rb.origem, rb.radares, rb.avisos, rb.parks, rb.tiles, rb.pendentes, net,
                     audio_tem_vozes() ? audio_pasta_vozes() : "sem vozes no cartão (só bipe)");
            lv_label_set_text(s_rg_base, b);
        }
        if (s_cfg_sd) {
            if (sdcard_montado())
                snprintf(b, sizeof b, "%lu MB  •  vozes: %s", (unsigned long)sdcard_mb(),
                         audio_tem_vozes() ? "sim" : "não (copie a pasta GuardBox_vozes)");
            else
                snprintf(b, sizeof b, "Sem cartão (usa a base da Europa incluída)");
            lv_label_set_text(s_cfg_sd, b);
        }
    }
    if (s_rg_msg_ate && esp_timer_get_time() > s_rg_msg_ate) {
        s_rg_msg_ate = 0;
        lv_label_set_text(s_rg_msg, "");
    }

    // alerta de radar
    radar_alerta_t a;
    radar_alerta(&a);
    mostrar(s_al, a.ativo);
    if (a.ativo) {
        snprintf(b, sizeof b, "%s%s", radar_tipo_txt[a.tipo], a.comunidade ? "  •  motoristas" : "");
        lv_label_set_text(s_al_tipo, b);
        if (a.dist >= 1000) snprintf(b, sizeof b, "%.1f km", a.dist / 1000.0f);
        else snprintf(b, sizeof b, "%d m", (a.dist / 10) * 10);
        lv_label_set_text(s_al_dist, b);
        bool aviso = RT_E_AVISO(a.tipo);
        lv_obj_set_style_border_color(s_al, aviso ? COR_AMARELO : COR_VERMELHO, 0);
        if (a.limite > 0 && !aviso) {
            snprintf(b, sizeof b, "%d", a.limite);
            lv_label_set_text(s_al_lim_txt, b);
            lv_obj_clear_flag(s_al_lim, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_al_lim, LV_OBJ_FLAG_HIDDEN);
        }
    }

    // camião parado com a jornada aberta: escolher pausa/martelo/carga
    bool ver_pa = t.aberta && t.tem_hora && t.parado_desde >= t.inicio && t.parado && t.parado_desde != s_pa_fechado && t.atividade == TACO_MARTELO;
    if (ver_pa) {
        fmt_hm(x, sizeof x, (int32_t)(t.agora - t.parado_desde));
        snprintf(b, sizeof b, "Camião parado há %s: em martelo", x);
        lv_label_set_text(s_pa_txt, b);
    }
    if (t.aberta && !t.parado) s_pa_fechado = -1;
    mostrar(s_pa, ver_pa);

    // a andar com a jornada fechada
    mostrar(s_pi, t.pede_inicio && t.tem_hora && esp_timer_get_time() > s_pi_ate && !ver_pa);

    // radar móvel: ainda está lá?
    mostrar(s_pq, radar_pergunta_ativa());
}

// ---------------------------------------------------------------- abertura
static lv_obj_t *s_agulha;
static lv_point_t s_agulha_pts[2];

static void agulha_anim(void *obj, int32_t v)   // v: 0..1000
{
    (void)obj;
    // ponteiro do velocímetro do logotipo: de -135° a +60°
    float ang = (-135.0f + 195.0f * v / 1000.0f) * (float)M_PI / 180.0f;
    s_agulha_pts[0].x = 70; s_agulha_pts[0].y = 78;
    s_agulha_pts[1].x = (lv_coord_t)(70 + 48 * sinf(ang));
    s_agulha_pts[1].y = (lv_coord_t)(78 - 48 * cosf(ang));
    lv_line_set_points(s_agulha, s_agulha_pts, 2);
}

static void barra_anim(void *bar, int32_t v) { lv_bar_set_value(bar, v, LV_ANIM_OFF); }

static void fim_abertura(lv_timer_t *t)
{
    lv_timer_del(t);
    lv_obj_t *antiga = lv_scr_act();
    lv_scr_load_anim(s_painel, LV_SCR_LOAD_ANIM_FADE_ON, 400, 0, false);
    lv_obj_del_delayed(antiga, 600);
}

static void criar_abertura(void)
{
    lv_obj_t *t = tela_nova();

    // escudo
    lv_obj_t *escudo = lv_obj_create(t);
    lv_obj_remove_style_all(escudo);
    lv_obj_set_size(escudo, 140, 160);
    lv_obj_align(escudo, LV_ALIGN_TOP_MID, 0, 42);
    lv_obj_set_style_bg_color(escudo, COR_CARTAO, 0);
    lv_obj_set_style_bg_opa(escudo, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(escudo, 40, 0);
    lv_obj_set_style_border_color(escudo, COR_DESTAQUE, 0);
    lv_obj_set_style_border_width(escudo, 5, 0);
    lv_obj_clear_flag(escudo, LV_OBJ_FLAG_SCROLLABLE);

    // velocímetro dentro do escudo
    lv_obj_t *mostrador = lv_arc_create(escudo);
    lv_obj_set_size(mostrador, 120, 120);
    lv_obj_set_pos(mostrador, 5, 18);
    lv_arc_set_rotation(mostrador, 135);
    lv_arc_set_bg_angles(mostrador, 0, 270);
    lv_arc_set_range(mostrador, 0, 100);
    lv_arc_set_value(mostrador, 0);
    lv_obj_remove_style(mostrador, NULL, LV_PART_KNOB);
    lv_obj_clear_flag(mostrador, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(mostrador, 10, LV_PART_MAIN);
    lv_obj_set_style_arc_width(mostrador, 10, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(mostrador, lv_color_hex(0x2A323B), LV_PART_MAIN);
    lv_obj_set_style_arc_color(mostrador, COR_DESTAQUE, LV_PART_INDICATOR);

    s_agulha = lv_line_create(escudo);
    lv_obj_set_pos(s_agulha, 0, 0);
    lv_obj_set_style_line_width(s_agulha, 6, 0);
    lv_obj_set_style_line_color(s_agulha, COR_TEXTO, 0);
    lv_obj_set_style_line_rounded(s_agulha, true, 0);
    agulha_anim(NULL, 0);
    lv_obj_t *eixo = lv_obj_create(escudo);
    lv_obj_remove_style_all(eixo);
    lv_obj_set_size(eixo, 16, 16);
    lv_obj_set_pos(eixo, 62, 70);
    lv_obj_set_style_radius(eixo, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(eixo, COR_DESTAQUE, 0);
    lv_obj_set_style_bg_opa(eixo, LV_OPA_COVER, 0);

    // textos
    lv_obj_t *nome = rotulo(t, &gb_font_56, COR_TEXTO, "GuardBox");
    lv_obj_align(nome, LV_ALIGN_TOP_MID, 0, 212);
    lv_obj_t *sub = rotulo(t, &gb_font_24, COR_FRACO, "SpeedGuard  •  TacoGuard");
    lv_obj_align(sub, LV_ALIGN_TOP_MID, 0, 282);

    lv_obj_t *barra = lv_bar_create(t);
    lv_obj_set_size(barra, 320, 8);
    lv_obj_align(barra, LV_ALIGN_TOP_MID, 0, 332);
    lv_bar_set_range(barra, 0, 100);
    lv_obj_set_style_bg_color(barra, COR_CARTAO, LV_PART_MAIN);
    lv_obj_set_style_bg_color(barra, COR_DESTAQUE, LV_PART_INDICATOR);

    char cred[96];
    snprintf(cred, sizeof cred, "Criado por Luiz Alberto Cardoso\ntecsattv@gmail.com  •  Versão %s", s_versao);
    lv_obj_t *c = rotulo(t, &gb_font_18, COR_FRACO, cred);
    lv_obj_set_style_text_align(c, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(c, LV_ALIGN_BOTTOM_MID, 0, -26);

    lv_scr_load(t);

    // animações: ponteiro sobe, arco enche, barra de progresso
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_agulha);
    lv_anim_set_exec_cb(&a, agulha_anim);
    lv_anim_set_values(&a, 0, 1000);
    lv_anim_set_time(&a, 2200);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);

    lv_anim_t b;
    lv_anim_init(&b);
    lv_anim_set_var(&b, mostrador);
    lv_anim_set_exec_cb(&b, (lv_anim_exec_xcb_t)lv_arc_set_value);
    lv_anim_set_values(&b, 0, 78);
    lv_anim_set_time(&b, 2200);
    lv_anim_set_path_cb(&b, lv_anim_path_ease_out);
    lv_anim_start(&b);

    lv_anim_t p;
    lv_anim_init(&p);
    lv_anim_set_var(&p, barra);
    lv_anim_set_exec_cb(&p, barra_anim);
    lv_anim_set_values(&p, 0, 100);
    lv_anim_set_time(&p, 3600);
    lv_anim_start(&p);

    lv_timer_create(fim_abertura, 4000, NULL);
}

void ui_start(const char *versao)
{
    s_versao = versao;
    config_carregar();
    aplicar_brilho();
    criar_painel();
    criar_config();
    criar_caixa_ota();
    criar_taco();
    criar_radar();
    criar_sobreposicoes();
    lv_timer_create(atualizar_estados, 300, NULL);
    lv_timer_create(atualizar_extra, 500, NULL);
    criar_abertura();
}
