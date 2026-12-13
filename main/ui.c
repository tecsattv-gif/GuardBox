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
#include "board_p4.h"
#include "wifi.h"
#include "ota.h"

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
static lv_obj_t *s_lim_valor;
static int64_t   s_acima_desde = 0;   // quando passou do limite (us), 0 = não está acima

// hora local: UTC + fuso escolhido nas configurações + horário de verão europeu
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
        static const int desvio[] = {0, 1, 2, -3};   // Portugal/UK, Europa Central, Europa Leste, Brasil
        int verao = (g_cfg.fuso <= 2 && verao_europeu(&g)) ? 1 : 0;   // o Brasil não tem horário de verão
        int h = ((g.hour + desvio[g_cfg.fuso] + verao) % 24 + 24) % 24;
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
    if (v > g_cfg.limite_kmh) {
        if (s_acima_desde == 0) s_acima_desde = agora;
        int passados = (int)((agora - s_acima_desde) / 1000000);
        int resta = g_cfg.contagem_s - passados;
        cor_velocidade(COR_VERMELHO);
        lv_obj_clear_flag(s_aviso, LV_OBJ_FLAG_HIDDEN);
        if (resta > 0) {
            snprintf(buf, sizeof buf, "Acima de %d km/h  •  %d:%02d", g_cfg.limite_kmh, resta / 60, resta % 60);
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
        cor_velocidade(v >= g_cfg.limite_kmh - 3 ? COR_AMARELO : COR_DESTAQUE);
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
static lv_obj_t *s_cfg_lim, *s_cfg_cont, *s_cfg_bri, *s_cfg_wifi, *s_cfg_ota;
static lv_obj_t *s_wf_estado, *s_wf_diag, *s_wf_lista, *s_senha_tit, *s_senha_ta;
static char s_rede_escolhida[33];

static void aplicar_brilho(void)
{
    board_p4_set_brightness((uint8_t)(g_cfg.brilho * 255 / 100));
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
    aplicar_brilho();
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) config_guardar();
}

static void fuso_muda(lv_event_t *e)
{
    lv_obj_t *bm = lv_event_get_target(e);
    uint16_t id = lv_btnmatrix_get_selected_btn(bm);
    if (id > 3) return;
    g_cfg.fuso = id;
    config_guardar();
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
    lv_obj_set_style_pad_bottom(lista, 14, 0);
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

    // 4) fuso
    lv_obj_t *c4 = linha(lista, 160, "Fuso horário", NULL);
    lv_obj_t *t4 = lv_obj_get_child(c4, 0);
    lv_obj_align(t4, LV_ALIGN_TOP_LEFT, 0, 0);
    static const char *fusos[] = {"Portugal / UK", "Europa Central", "\n", "Europa Leste", "Brasil", ""};
    lv_obj_t *bm = lv_btnmatrix_create(c4);
    lv_btnmatrix_set_map(bm, fusos);
    lv_btnmatrix_set_btn_ctrl_all(bm, LV_BTNMATRIX_CTRL_CHECKABLE);
    lv_btnmatrix_set_one_checked(bm, true);
    lv_btnmatrix_set_btn_ctrl(bm, g_cfg.fuso, LV_BTNMATRIX_CTRL_CHECKED);
    lv_obj_set_size(bm, 470, 124);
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
    lv_obj_t *d4 = rotulo(c4, &gb_font_18, COR_FRACO, "Europa: horário de verão\nautomático");
    lv_obj_align(d4, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    // 5) Wi-Fi
    lv_obj_t *c5 = linha(lista, 92, "Wi-Fi", " ");
    s_cfg_wifi = lv_obj_get_child(c5, 1);
    lv_obj_t *bw = botao(c5, &gb_font_24, "Redes", 150, 60, wifi_ver_lista);
    lv_obj_align(bw, LV_ALIGN_RIGHT_MID, 0, 0);

    // 6) atualizações
    lv_obj_t *c6 = linha(lista, 92, "Atualização automática", " ");
    s_cfg_ota = lv_obj_get_child(c6, 1);
    lv_obj_t *bo = botao(c6, &gb_font_24, "Procurar", 150, 60, ota_verificar_cb);
    lv_obj_align(bo, LV_ALIGN_RIGHT_MID, 0, 0);

    // sobre
    char sobre[96];
    snprintf(sobre, sizeof sobre, "GuardBox %s  •  Luiz Alberto Cardoso", s_versao);
    lv_obj_t *so = rotulo(lista, &gb_font_18, COR_FRACO, sobre);
    (void)so;

    criar_wifi();
}

// ---------------------------------------------------------------- avisos de atualização
static lv_obj_t *s_ota_caixa, *s_ota_txt, *s_ota_barra, *s_ota_sim, *s_ota_nao;
static bool s_ota_mostrado = false;

static void ota_sim(lv_event_t *e) { (void)e; ota_aceitar(); }
static void ota_nao(lv_event_t *e) { (void)e; ota_recusar(); lv_obj_add_flag(s_ota_caixa, LV_OBJ_FLAG_HIDDEN); }

static void criar_caixa_ota(void)
{
    s_ota_caixa = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_ota_caixa);
    lv_obj_set_size(s_ota_caixa, 560, 250);
    lv_obj_center(s_ota_caixa);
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
    char b[96];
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
    ota_estado_t o = ota_estado();
    switch (o) {
        case OTA_A_VERIFICAR:   snprintf(b, sizeof b, "A procurar versão nova…"); break;
        case OTA_EM_DIA:        snprintf(b, sizeof b, "Versão %s é a mais recente", s_versao); break;
        case OTA_DISPONIVEL:    snprintf(b, sizeof b, "Versão nova: %s", ota_versao_nova()); break;
        case OTA_A_DESCARREGAR: snprintf(b, sizeof b, "A instalar… %d%%", ota_progresso()); break;
        case OTA_ERRO:          snprintf(b, sizeof b, "%s", ota_erro()); break;
        default:                snprintf(b, sizeof b, w == WIFI_LIGADO ? "Versão %s" : "Precisa de Wi-Fi (versão %s)", s_versao); break;
    }
    lv_label_set_text(s_cfg_ota, b);

    // caixa de autorização: só com o camião parado
    gps_data_t g;
    gps_get(&g);
    bool parado = !g.valid || g.speed_kmh < 5;
    if (o == OTA_DISPONIVEL && parado) {
        if (!s_ota_mostrado || lv_obj_has_flag(s_ota_caixa, LV_OBJ_FLAG_HIDDEN)) {
            if (!s_ota_mostrado) {
                snprintf(b, sizeof b, "Há uma versão nova do GuardBox: %s\nInstalar agora?", ota_versao_nova());
                lv_label_set_text(s_ota_txt, b);
                lv_obj_clear_flag(s_ota_sim, LV_OBJ_FLAG_HIDDEN);
                lv_obj_clear_flag(s_ota_nao, LV_OBJ_FLAG_HIDDEN);
                lv_label_set_text(lv_obj_get_child(s_ota_nao, 0), "Agora não");
                lv_obj_add_flag(s_ota_barra, LV_OBJ_FLAG_HIDDEN);
                lv_obj_clear_flag(s_ota_caixa, LV_OBJ_FLAG_HIDDEN);
                s_ota_mostrado = true;
            }
        }
    } else if (o == OTA_A_DESCARREGAR) {
        snprintf(b, sizeof b, "A instalar a versão %s…\nNão desligue o GuardBox", ota_versao_nova());
        lv_label_set_text(s_ota_txt, b);
        lv_obj_add_flag(s_ota_sim, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_ota_nao, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_ota_barra, LV_OBJ_FLAG_HIDDEN);
        lv_bar_set_value(s_ota_barra, ota_progresso(), LV_ANIM_OFF);
        lv_obj_clear_flag(s_ota_caixa, LV_OBJ_FLAG_HIDDEN);
    } else if (o == OTA_ERRO && !lv_obj_has_flag(s_ota_caixa, LV_OBJ_FLAG_HIDDEN)) {
        snprintf(b, sizeof b, "A atualização falhou\n%s", ota_erro());
        lv_label_set_text(s_ota_txt, b);
        lv_obj_add_flag(s_ota_barra, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_ota_sim, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_ota_nao, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(lv_obj_get_child(s_ota_nao, 0), "Fechar");
    }
    if (o != OTA_DISPONIVEL && o != OTA_A_DESCARREGAR) s_ota_mostrado = false;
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
    snprintf(lbuf, sizeof lbuf, "%d km/h", g_cfg.limite_kmh);
    s_lim_valor = rotulo(lim, &gb_font_34, COR_TEXTO, lbuf);
    lv_obj_align(s_lim_valor, LV_ALIGN_BOTTOM_LEFT, 0, 0);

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
    config_carregar();
    aplicar_brilho();
    criar_painel();
    criar_config();
    criar_caixa_ota();
    lv_timer_create(atualizar_estados, 300, NULL);
    criar_abertura();
}
