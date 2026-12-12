// GuardBox - telas (LVGL 8.3, paisagem 800x480)
// 1) Abertura: logotipo (escudo com velocímetro), nome, créditos e versão.
// 2) Painel: velocidade grande, arco do velocímetro, satélites, hora e aviso de 90 km/h.
#include "ui.h"

#include <stdio.h>
#include <math.h>
#include "lvgl.h"
#include "esp_timer.h"
#include "gps.h"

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

#define LIMITE_KMH     90     // limitador do caminhão (vai para os Ajustes)
#define CONTAGEM_S     60     // contagem de velocidade excedida (1 minuto)
#define VEL_MAX_ARCO  130

static const char *s_versao = "";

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
static lv_obj_t *s_arco, *s_vel, *s_kmh, *s_hora, *s_sats, *s_sats_txt;
static lv_obj_t *s_estado, *s_hdop, *s_pos, *s_aviso, *s_aviso_txt;
static int64_t   s_acima_desde = 0;   // quando passou do limite (us), 0 = não está acima

// hora local de Portugal/Reino Unido (UTC + horário de verão europeu)
static int dia_semana(int y, int m, int d)   // 0 = domingo
{
    static const int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) y -= 1;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}
static bool verao_europeu(const gps_data_t *g)
{
    if (g->month < 3 || g->month > 10) return false;
    if (g->month > 3 && g->month < 10) return true;
    // último domingo do mês, às 01:00 UTC
    int ultimo = 31 - dia_semana(g->year, g->month, 31);
    bool depois = (g->day > ultimo) || (g->day == ultimo && g->hour >= 1);
    return g->month == 3 ? depois : !depois;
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

    // satélites
    char buf[64];
    snprintf(buf, sizeof buf, "%u", g.sats);
    lv_label_set_text(s_sats, sem_dados ? "–" : buf);

    // estado do GPS
    if (sem_dados) {
        lv_label_set_text(s_estado, "Sem sinal do GPS\nVerifique o cabo no conector INPUT");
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
        int h = (g.hour + (verao_europeu(&g) ? 1 : 0)) % 24;
        snprintf(buf, sizeof buf, "%02d:%02u", h, g.min);
        lv_label_set_text(s_hora, buf);
    }

    // precisão e posição
    if (g.valid && !sem_dados) {
        snprintf(buf, sizeof buf, "%.1f", g.hdop);
        lv_label_set_text(s_hdop, buf);
        snprintf(buf, sizeof buf, "%.5f\n%.5f", g.lat, g.lon);
        lv_label_set_text(s_pos, buf);
    } else {
        lv_label_set_text(s_hdop, "–");
        lv_label_set_text(s_pos, "–\n–");
    }

    // velocidade
    int v = (g.valid && !sem_dados) ? (int)lroundf(g.speed_kmh) : 0;
    if (v < 2) v = 0;   // parado: ignora o "ruído" do GPS
    if (g.valid && !sem_dados) {
        snprintf(buf, sizeof buf, "%d", v);
        lv_label_set_text(s_vel, buf);
    } else {
        lv_label_set_text(s_vel, "--");
    }
    lv_arc_set_value(s_arco, v > VEL_MAX_ARCO ? VEL_MAX_ARCO : v);

    // aviso de velocidade excedida: contagem de 1 minuto acima de 90
    if (v > LIMITE_KMH) {
        if (s_acima_desde == 0) s_acima_desde = agora;
        int passados = (int)((agora - s_acima_desde) / 1000000);
        int resta = CONTAGEM_S - passados;
        cor_velocidade(COR_VERMELHO);
        lv_obj_clear_flag(s_aviso, LV_OBJ_FLAG_HIDDEN);
        if (resta > 0) {
            snprintf(buf, sizeof buf, "Acima de %d km/h  •  %d:%02d", LIMITE_KMH, resta / 60, resta % 60);
            // últimos 20 segundos: o aviso pisca
            bool pisca = resta <= 20 && ((agora / 500000) % 2);
            lv_obj_set_style_bg_opa(s_aviso, pisca ? LV_OPA_40 : LV_OPA_COVER, 0);
        } else {
            snprintf(buf, sizeof buf, "Velocidade excedida — tempo excedido");
            lv_obj_set_style_bg_opa(s_aviso, LV_OPA_COVER, 0);
        }
        lv_label_set_text(s_aviso_txt, buf);
    } else {
        s_acima_desde = 0;
        lv_obj_add_flag(s_aviso, LV_OBJ_FLAG_HIDDEN);
        cor_velocidade(v >= LIMITE_KMH - 3 ? COR_AMARELO : COR_DESTAQUE);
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

static void criar_painel(void)
{
    s_painel = tela_nova();

    // barra de cima
    lv_obj_t *nome = rotulo(s_painel, &gb_font_24, COR_TEXTO, "GuardBox");
    lv_obj_align(nome, LV_ALIGN_TOP_LEFT, 22, 14);
    s_hora = rotulo(s_painel, &gb_font_34, COR_TEXTO, "--:--");
    lv_obj_align(s_hora, LV_ALIGN_TOP_MID, -110, 8);
    lv_obj_t *ico = rotulo(s_painel, &lv_font_montserrat_20, COR_DESTAQUE, LV_SYMBOL_GPS);
    lv_obj_align(ico, LV_ALIGN_TOP_RIGHT, -96, 18);
    s_sats = rotulo(s_painel, &gb_font_24, COR_TEXTO, "–");
    lv_obj_align(s_sats, LV_ALIGN_TOP_RIGHT, -60, 14);
    s_sats_txt = rotulo(s_painel, &gb_font_18, COR_FRACO, "sat");
    lv_obj_align(s_sats_txt, LV_ALIGN_TOP_RIGHT, -22, 18);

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
    lv_obj_align_to(s_vel, s_arco, LV_ALIGN_CENTER, 0, -12);
    s_kmh = rotulo(s_painel, &gb_font_24, COR_FRACO, "km/h");
    lv_obj_align_to(s_kmh, s_arco, LV_ALIGN_BOTTOM_MID, 0, -46);

    // coluna da direita
    lv_obj_t *col = lv_obj_create(s_painel);
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, 270, 400);
    lv_obj_align(col, LV_ALIGN_TOP_RIGHT, -20, 62);
    lv_obj_clear_flag(col, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *lim = cartao(col, 0, 0, 270, 92);
    lv_obj_t *lt = rotulo(lim, &gb_font_18, COR_FRACO, "Limite do caminhão");
    lv_obj_align(lt, LV_ALIGN_TOP_LEFT, 0, 0);
    char lbuf[24];
    snprintf(lbuf, sizeof lbuf, "%d km/h", LIMITE_KMH);
    lv_obj_t *lv = rotulo(lim, &gb_font_34, COR_TEXTO, lbuf);
    lv_obj_align(lv, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    lv_obj_t *e = cartao(col, 0, 104, 270, 92);
    lv_obj_t *et = rotulo(e, &gb_font_18, COR_FRACO, "GPS");
    lv_obj_align(et, LV_ALIGN_TOP_LEFT, 0, 0);
    s_estado = rotulo(e, &gb_font_18, COR_AMARELO, "Iniciando…");
    lv_obj_set_width(s_estado, 242);
    lv_label_set_long_mode(s_estado, LV_LABEL_LONG_WRAP);
    lv_obj_align(s_estado, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    info(col, 208, "Precisão (HDOP)", &s_hdop, &gb_font_34);
    lv_obj_t *pc = info(col, 312, "Posição", &s_pos, &gb_font_18);
    (void)pc;

    // faixa de aviso (escondida até passar do limite)
    s_aviso = lv_obj_create(s_painel);
    lv_obj_remove_style_all(s_aviso);
    lv_obj_set_size(s_aviso, 460, 54);
    lv_obj_align(s_aviso, LV_ALIGN_BOTTOM_LEFT, 10, -8);
    lv_obj_set_style_bg_color(s_aviso, COR_VERMELHO, 0);
    lv_obj_set_style_bg_opa(s_aviso, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_aviso, 14, 0);
    s_aviso_txt = rotulo(s_aviso, &gb_font_24, lv_color_white(), "");
    lv_obj_center(s_aviso_txt);
    lv_obj_add_flag(s_aviso, LV_OBJ_FLAG_HIDDEN);

    lv_timer_create(atualizar_painel, 100, NULL);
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
    criar_painel();
    criar_abertura();
}
