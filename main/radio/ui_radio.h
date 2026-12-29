// Telas da rádio, no desenho do GuardBox. Incluído por ui.c (usa os ajudantes de lá: rotulo, cartao, botao, linha...).
#include "comum.h"
#include "fio.h"
#include "dsp.h"
#include "../lvgl_glue.h"
#include <ctype.h>
#include "esp_system.h"
#include "esp_heap_caps.h"
LV_FONT_DECLARE(rn_28);
#define CORACAO "\xEF\x80\x84"
#define COR_BOTAO lv_color_hex(0x2A323B)
#define COR_ESCURO lv_color_hex(0x0E1114)
#define COR_AMADA lv_color_hex(0xFF5C7A)

static lv_obj_t *s_r_tela, *s_r_lista_t, *s_r_busca_t, *s_r_eq_t, *s_r_aj_t, *s_r_bt_t, *s_r_ctl_t, *s_r_cod_t;
static lv_obj_t *s_pn_r_tit, *s_pn_r_val, *s_pn_r_play;
static lv_obj_t *s_r_num, *s_r_nome, *s_r_mus, *s_r_fav, *s_r_guardar, *s_r_tirar, *s_r_play, *s_r_vol, *s_r_vol_n, *s_r_bt, *s_r_esp;
static lv_obj_t *s_r_lista, *s_r_todas, *s_r_so;
static unsigned s_r_v_lista = ~0u, s_r_v_fav = ~0u, s_r_v_busca = ~0u, s_r_v_bt = ~0u;
static int s_r_marcada = -1;
static char s_r_msg[90];
static int64_t s_r_msg_ate;

static void r_por(lv_obj_t *l, const char *t) { if (strcmp(lv_label_get_text(l), t)) lv_label_set_text(l, t); }
static void r_avisar(const char *t) { snprintf(s_r_msg, sizeof s_r_msg, "%s", t); s_r_msg_ate = esp_timer_get_time() + 5000000; }
static void r_outra_vez(void) { radionet_outra_vez(); esp_restart(); }
static void r_abrir(lv_event_t *e)
{
    (void)e;
    if (radionet_ok()) ir_para(s_r_tela, true);
    else if (radionet_segura()) confirmar("Rádio desligada", "A placa reiniciou por erro várias vezes\ne a rádio foi desligada.\nLigar outra vez? O aparelho reinicia.", r_outra_vez);
}
static void r_voltar(lv_event_t *e) { (void)e; ir_para(s_r_tela, false); }
static void r_voltar_aj(lv_event_t *e) { (void)e; ir_para(s_r_aj_t, false); }
static void r_voltar_lista(lv_event_t *e) { (void)e; ir_para(s_r_lista_t, false); }

static void r_ligar(lv_event_t *e)  { (void)e; if (radionet_ok()) radio_tocar(!radio_a_tocar()); }
static void r_ant(lv_event_t *e)    { (void)e; radio_mudar(-1); }
static void r_prox(lv_event_t *e)   { (void)e; radio_mudar(1); }

static const char *r_estado(const radio_t *r, bool *mau)
{
    *mau = false;
    if (radionet_parou_sozinha() && r->est == R_PARADA) { *mau = true; return "A placa reiniciou duas vezes: a rádio ficou parada"; }
    switch (r->est) {
    case R_SEM_WIFI: *mau = true; return "Sem internet";
    case R_LISTA:    return "Baixando a lista…";
    case R_LIGAR:    return "Ligando à rádio…";
    case R_CARREGAR: return "Carregando o som…";
    case R_ERRO:     *mau = true; return "Não abriu. Tentando de novo…";
    case R_FORMATO:  *mau = true; return "Formato de som que não dá para tocar";
    case R_PARADA:   return "Parada";
    default:         if (lig_espera()) { *mau = true; return "Sem som: à espera do Bluetooth"; }
                     return r->musica[0] ? r->musica : "No ar";
    }
}

// ---------------------------------------------------------------- cartão do painel
static void r_cartao(lv_obj_t *col, int y, int h)
{
    lv_obj_t *c = cartao(col, 0, y, 270, h);
    lv_obj_set_style_pad_ver(c, 8, 0);
    lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(c, lv_color_hex(0x232A32), LV_STATE_PRESSED);
    lv_obj_add_event_cb(c, r_abrir, LV_EVENT_CLICKED, NULL);
    s_pn_r_tit = rotulo(c, &gb_font_18, COR_FRACO, "Rádio");
    lv_obj_set_size(s_pn_r_tit, 180, 22);
    lv_label_set_long_mode(s_pn_r_tit, LV_LABEL_LONG_CLIP);
    lv_obj_align(s_pn_r_tit, LV_ALIGN_TOP_LEFT, 0, 0);
    s_pn_r_val = rotulo(c, &gb_font_24, COR_TEXTO, radionet_ok() ? "Parada" : radionet_segura() ? "Desligada" : "Indisponível");
    lv_obj_set_size(s_pn_r_val, 180, 30);
    lv_label_set_long_mode(s_pn_r_val, LV_LABEL_LONG_CLIP);
    lv_obj_align(s_pn_r_val, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    if (!radionet_ok()) return;
    lv_obj_t *b = botao(c, &rn_28, LV_SYMBOL_PLAY, 60, h - 16, r_ligar);
    lv_obj_align(b, LV_ALIGN_RIGHT_MID, 6, 0);
    s_pn_r_play = lv_obj_get_child(b, 0);
}

// ---------------------------------------------------------------- tela principal
static uint8_t s_r_alt[BARRAS], s_r_pico[BARRAS];
static void r_desenhar(lv_event_t *e)
{
    lv_draw_ctx_t *dc = lv_event_get_draw_ctx(e);
    lv_area_t c;
    lv_obj_get_coords(lv_event_get_target(e), &c);
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = 3;
    int h = lv_area_get_height(&c) - 6;
    for (int i = 0; i < BARRAS; i++) {
        lv_area_t a = {.x1 = c.x1 + i * 47, .x2 = c.x1 + i * 47 + 38, .y2 = c.y2};
        int y = s_r_alt[i] * h / 100;
        for (int z = 0; z < 3 && (y > 0 || !z); z++) {   // verde, amarelo e vermelho
            static const uint8_t ate[4] = {0, 60, 82, 100};
            int de = ate[z] * h / 100, fim = LV_MIN(y, ate[z + 1] * h / 100);
            if (z && fim <= de) break;
            d.bg_color = z == 0 ? COR_DESTAQUE : z == 1 ? COR_AMARELO : COR_VERMELHO;
            a.y1 = c.y2 - LV_MAX(fim, 3);
            a.y2 = c.y2 - de;
            lv_draw_rect(dc, &d, &a);
        }
        if (s_r_pico[i] > 4) {
            d.bg_color = COR_TEXTO;
            a.y1 = c.y2 - 5 - s_r_pico[i] * h / 100;
            a.y2 = a.y1 + 2;
            lv_draw_rect(dc, &d, &a);
        }
    }
}
static void r_barras(lv_timer_t *x)   // 10 vezes por segundo, só com a tela da rádio aberta
{
    (void)x;
    if (lv_scr_act() != s_r_tela) return;
    uint8_t v[BARRAS] = {0};
    radio_t r;
    radio_estado(&r);
    if (r.est == R_TOCAR) dsp_barras(v);
    bool mudou = false;
    for (int i = 0; i < BARRAS; i++) {
        int n = v[i] > s_r_alt[i] ? v[i] : s_r_alt[i] > 16 ? LV_MAX(s_r_alt[i] - 16, v[i]) : v[i];
        int p = n >= s_r_pico[i] ? n : s_r_pico[i] > 4 ? s_r_pico[i] - 4 : 0;
        if (n != s_r_alt[i] || p != s_r_pico[i]) mudou = true;
        s_r_alt[i] = n;
        s_r_pico[i] = p;
    }
    if (mudou) lv_obj_invalidate(s_r_esp);
}

static void r_por_vol(int v)
{
    char b[8];
    snprintf(b, sizeof b, "%d%%", v);
    r_por(s_r_vol_n, b);
}
static void r_vol_cb(lv_event_t *e)
{
    int v = lv_slider_get_value(s_r_vol);
    radio_volume(v);
    r_por_vol(v);
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) radio_volume_guardar();
}
static lv_obj_t *r_barra(lv_obj_t *pai, int w, int h, int de, int ate, int v)
{
    lv_obj_t *s = lv_slider_create(pai);
    lv_obj_set_size(s, w, h);
    lv_slider_set_range(s, de, ate);
    lv_slider_set_value(s, v, LV_ANIM_OFF);
    lv_obj_set_ext_click_area(s, 18);
    lv_obj_set_style_bg_color(s, COR_BOTAO, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, COR_DESTAQUE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s, COR_TEXTO, LV_PART_KNOB);
    lv_obj_set_style_pad_all(s, 8, LV_PART_KNOB);
    return s;
}
static void r_fav_cb(lv_event_t *e)
{
    (void)e;
    radio_t r;
    radio_estado(&r);
    if (r.n && !r.avulsa) fav_trocar(r.idx);
}
static void r_guardar_cb(lv_event_t *e) { (void)e; r_avisar(radio_guardar() ? "Guardada na lista" : "Não deu: a lista está cheia"); }
static char s_r_a_tirar[LISTA_NOME];
static void r_tirar_sim(void)
{
    radio_t r;
    radio_estado(&r);
    if (r.minha && !strcmp(r.nome, s_r_a_tirar)) radio_tirar();   // a rádio pode ter mudado pelo telefone
}
static void r_tirar_cb(lv_event_t *e)
{
    (void)e;
    radio_t r;
    char t[130];
    radio_estado(&r);
    if (!r.minha) return;
    strcpy(s_r_a_tirar, r.nome);
    snprintf(t, sizeof t, lista_so_aqui(r.idx) ? "Tirar da lista: %s?" : "Apagar %s?\nSai também da lista dos telefones.", r.nome);
    confirmar("Apagar rádio", t, r_tirar_sim);
}
static void r_mostrar_marcada(void);
static void r_ver_lista(lv_event_t *e) { (void)e; ir_para(s_r_lista_t, true); r_mostrar_marcada(); }
static void r_ver_eq(lv_event_t *e)    { (void)e; ir_para(s_r_eq_t, true); }
static void r_ver_aj(lv_event_t *e)    { (void)e; ir_para(s_r_aj_t, true); }
static void r_ver_bt(lv_event_t *e);

static void r_criar_tela(void)
{
    lv_obj_t *t = s_r_tela = tela_nova(), *b;
    botao_voltar(t, voltar_painel);
    s_r_num = rotulo(t, &gb_font_18, COR_FRACO, "");
    lv_obj_set_size(s_r_num, 250, 24);
    lv_label_set_long_mode(s_r_num, LV_LABEL_LONG_DOT);
    lv_obj_align(s_r_num, LV_ALIGN_TOP_LEFT, 184, 26);
    b = botao(t, &lv_font_montserrat_20, LV_SYMBOL_SETTINGS, 64, 52, r_ver_aj);
    lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -16, 10);
    b = botao(t, &gb_font_24, "Equalizador", 170, 52, r_ver_eq);
    lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -92, 10);
    b = botao(t, &gb_font_24, "Lista", 90, 52, r_ver_lista);
    lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -274, 10);

    s_r_nome = rotulo(t, &gb_font_34, COR_TEXTO, "");
    lv_obj_set_size(s_r_nome, 590, 44);
    lv_label_set_long_mode(s_r_nome, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(s_r_nome, 24, 84);
    s_r_mus = rotulo(t, &gb_font_24, COR_DESTAQUE, "");
    lv_obj_set_size(s_r_mus, 752, 32);
    lv_label_set_long_mode(s_r_mus, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(s_r_mus, 24, 142);
    b = botao(t, &rn_28, CORACAO, 72, 56, r_fav_cb);
    lv_obj_set_pos(b, 704, 78);
    s_r_fav = b;
    s_r_tirar = botao(t, &gb_font_18, "Apagar", 72, 56, r_tirar_cb);
    lv_obj_set_pos(s_r_tirar, 622, 78);
    s_r_guardar = botao(t, &gb_font_24, "Guardar", 130, 56, r_guardar_cb);
    lv_obj_set_style_bg_color(s_r_guardar, COR_DESTAQUE, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(s_r_guardar, 0), COR_ESCURO, 0);
    lv_obj_set_pos(s_r_guardar, 646, 78);
    lv_obj_add_flag(s_r_tirar, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_r_guardar, LV_OBJ_FLAG_HIDDEN);

    s_r_esp = lv_obj_create(t);
    lv_obj_remove_style_all(s_r_esp);
    lv_obj_set_pos(s_r_esp, 28, 186);
    lv_obj_set_size(s_r_esp, 744, 116);
    lv_obj_clear_flag(s_r_esp, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_r_esp, r_desenhar, LV_EVENT_DRAW_MAIN, NULL);

    b = rotulo(t, &gb_font_24, COR_FRACO, "Volume");
    lv_obj_set_pos(b, 24, 322);
    s_r_vol = r_barra(t, 536, 20, 0, 100, radio_volume_atual());
    lv_obj_set_pos(s_r_vol, 142, 327);
    lv_obj_add_event_cb(s_r_vol, r_vol_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_r_vol, r_vol_cb, LV_EVENT_RELEASED, NULL);
    s_r_vol_n = rotulo(t, &gb_font_24, COR_DESTAQUE, "");
    lv_obj_align(s_r_vol_n, LV_ALIGN_TOP_RIGHT, -24, 322);
    r_por_vol(radio_volume_atual());

    b = botao(t, &rn_28, LV_SYMBOL_PREV, 160, 80, r_ant);
    lv_obj_set_pos(b, 24, 372);
    b = botao(t, &rn_28, LV_SYMBOL_PLAY, 200, 80, r_ligar);
    lv_obj_set_pos(b, 196, 372);
    lv_obj_set_style_bg_color(b, COR_DESTAQUE, 0);
    s_r_play = lv_obj_get_child(b, 0);
    lv_obj_set_style_text_color(s_r_play, COR_ESCURO, 0);
    b = botao(t, &rn_28, LV_SYMBOL_NEXT, 160, 80, r_prox);
    lv_obj_set_pos(b, 408, 372);
    b = botao(t, &gb_font_18, "", 196, 80, r_ver_bt);
    lv_obj_set_pos(b, 580, 372);
    s_r_bt = lv_obj_get_child(b, 0);
    lv_obj_set_width(s_r_bt, 180);
    lv_obj_set_style_text_align(s_r_bt, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(s_r_bt);
}

// ---------------------------------------------------------------- lista
static lv_obj_t *r_linha_de(int i)
{
    for (unsigned k = 0; k < lv_obj_get_child_cnt(s_r_lista); k++) {
        lv_obj_t *b = lv_obj_get_child(s_r_lista, k);
        if ((int)(intptr_t)lv_obj_get_user_data(b) == i) return b;
    }
    return NULL;
}
static void r_pintar(int i, bool sim)
{
    lv_obj_t *b = i >= 0 ? r_linha_de(i) : NULL;
    if (!b) return;
    lv_obj_set_style_bg_color(b, sim ? COR_DESTAQUE : COR_CARTAO, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(b, 0), sim ? COR_ESCURO : COR_TEXTO, 0);
}
static void r_mostrar_marcada(void)
{
    lv_obj_t *b = s_r_marcada >= 0 ? r_linha_de(s_r_marcada) : NULL;
    if (b) { lv_obj_update_layout(s_r_lista); lv_obj_scroll_to_view(b, LV_ANIM_OFF); }
}
static void r_escolher(lv_event_t *e)
{
    radio_ir((int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e)));
    ir_para(s_r_tela, false);
}
static void r_fav_linha(lv_event_t *e)
{
    lv_obj_t *c = lv_event_get_current_target(e);
    int f = fav_trocar((int)(intptr_t)lv_obj_get_user_data(lv_obj_get_parent(c)));
    if (f < 0) return;
    lv_obj_set_style_text_color(lv_obj_get_child(c, 0), f ? COR_AMADA : lv_color_hex(0x4A555F), 0);
    if (!fav_so()) s_r_v_fav = fav_versao();   // só muda este coração, sem perder o lugar na lista
}
static lv_obj_t *r_rolar(lv_obj_t *t, int y, int h)
{
    lv_obj_t *l = lv_obj_create(t);
    lv_obj_remove_style_all(l);
    lv_obj_set_pos(l, 16, y);
    lv_obj_set_size(l, 776, h);
    lv_obj_set_flex_flow(l, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_gap(l, 8, 0);
    lv_obj_set_style_pad_bottom(l, 36, 0);
    lv_obj_set_scroll_dir(l, LV_DIR_VER);
    return l;
}
static void r_por_so(void)
{
    for (int k = 0; k < 2; k++) {
        lv_obj_t *b = k ? s_r_so : s_r_todas;
        bool s = fav_so() == (k == 1);
        lv_obj_set_style_bg_color(b, s ? COR_DESTAQUE : COR_BOTAO, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(b, 0), s ? COR_ESCURO : COR_TEXTO, 0);
    }
}
static void r_vazio(lv_obj_t *l, const char *t)
{
    lv_obj_t *x = rotulo(l, &gb_font_24, COR_FRACO, t);
    lv_obj_set_width(x, 740);
}
static void r_encher(int n, int atual)
{
    static char url[LISTA_URL];
    int linhas = 0;
    lv_obj_clean(s_r_lista);
    for (int i = 0; i < n; i++) {
        char nome[LISTA_NOME], t[LISTA_NOME + 8];
        if (!lista_ler(i, nome, sizeof nome, url, sizeof url)) { snprintf(nome, sizeof nome, "?"); url[0] = 0; }
        bool f = fav_url(url);
        if (fav_so() && !f) continue;
        snprintf(t, sizeof t, "%d. %s", i + 1, nome);
        lv_obj_t *b = botao(s_r_lista, &gb_font_24, t, 380, 62, r_escolher);
        lv_obj_set_style_bg_color(b, COR_CARTAO, 0);
        lv_obj_set_ext_click_area(b, 0);
        lv_obj_set_user_data(b, (void *)(intptr_t)i);
        lv_obj_t *l = lv_obj_get_child(b, 0);
        lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
        lv_obj_set_size(l, 300, 30);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 14, 0);
        lv_obj_t *c = lv_obj_create(b);
        lv_obj_remove_style_all(c);
        lv_obj_set_size(c, 62, 62);
        lv_obj_align(c, LV_ALIGN_RIGHT_MID, 0, 0);
        lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(c, r_fav_linha, LV_EVENT_CLICKED, NULL);
        lv_obj_center(rotulo(c, &rn_28, f ? COR_AMADA : lv_color_hex(0x4A555F), CORACAO));
        linhas++;
    }
    if (!linhas) r_vazio(s_r_lista, n ? "Ainda não há favoritas. Toque no coração de uma rádio para a pôr aqui."
                                       : "Ainda não há lista. Ponha o código do app WebRádio: Voltar, botão da roda dentada, Código da lista.");
    s_r_marcada = n ? atual : -1;
    r_pintar(s_r_marcada, true);
}
static void r_so_cb(lv_event_t *e)
{
    if (fav_so() == (lv_event_get_current_target(e) == s_r_so)) return;
    fav_so_por(!fav_so());
    radio_t r;
    radio_estado(&r);
    r_por_so();
    s_r_v_fav = fav_versao();
    r_encher(r.n, r.idx);
    r_mostrar_marcada();
}
static void r_ver_busca(lv_event_t *e) { (void)e; ir_para(s_r_busca_t, true); }
static void r_criar_lista(void)
{
    s_r_lista_t = tela_nova();
    botao_voltar(s_r_lista_t, r_voltar);
    s_r_todas = botao(s_r_lista_t, &gb_font_24, "Todas", 120, 52, r_so_cb);
    lv_obj_set_pos(s_r_todas, 190, 10);
    s_r_so = botao(s_r_lista_t, &gb_font_24, "Favoritas", 150, 52, r_so_cb);
    lv_obj_set_pos(s_r_so, 320, 10);
    lv_obj_t *b = botao(s_r_lista_t, &gb_font_24, "Buscar na internet", 260, 52, r_ver_busca);
    lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -16, 10);
    s_r_lista = r_rolar(s_r_lista_t, 74, 400);
    r_por_so();
}

// ---------------------------------------------------------------- busca na internet
static const char *const r_p_nome[] = {"País: todos", "Brasil", "Portugal", "Espanha", "França", "Itália", "Alemanha"};
static const char *const r_p_cod[] = {"", "BR", "PT", "ES", "FR", "IT", "DE"};
static lv_obj_t *s_r_b_ta, *s_r_b_kb, *s_r_b_lista, *s_r_b_pais;
static int s_r_pais;

static void r_teclado(bool sim)
{
    if (sim) lv_obj_clear_flag(s_r_b_kb, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(s_r_b_kb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_height(s_r_b_lista, sim ? 76 : 400);
}
static void r_procurar(lv_event_t *e)
{
    (void)e;
    char t[32];
    snprintf(t, sizeof t, "%s", lv_textarea_get_text(s_r_b_ta));
    for (int n = strlen(t); n && t[n - 1] == ' '; ) t[--n] = 0;
    if (strlen(t) < 2) return;
    r_teclado(false);
    busca_pedir(t, r_p_cod[s_r_pais]);
}
static void r_escrever(lv_event_t *e) { (void)e; r_teclado(true); }
static void r_pais_cb(lv_event_t *e)
{
    (void)e;
    s_r_pais = (s_r_pais + 1) % 7;
    num_gravar("pais", s_r_pais);
    r_por(s_r_b_pais, r_p_nome[s_r_pais]);
    if (lv_obj_has_flag(s_r_b_kb, LV_OBJ_FLAG_HIDDEN)) r_procurar(NULL);
}
static void r_achada(lv_event_t *e)
{
    static achada_t a;
    if (!busca_ler((int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e)), &a)) return;
    radio_avulsa(a.nome, a.url);
    ir_para(s_r_tela, false);
}
static lv_obj_t *r_linha2(lv_obj_t *lista, const char *nome, const char *info, int i, lv_event_cb_t cb)   // duas linhas de texto
{
    lv_obj_t *b = botao(lista, &gb_font_24, nome, 380, 72, cb);
    lv_obj_set_style_bg_color(b, COR_CARTAO, 0);
    lv_obj_set_ext_click_area(b, 0);
    lv_obj_set_user_data(b, (void *)(intptr_t)i);
    lv_obj_t *l = lv_obj_get_child(b, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
    lv_obj_set_size(l, 352, 30);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, 14, 9);
    l = rotulo(b, &gb_font_18, COR_FRACO, info);
    lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
    lv_obj_set_size(l, 352, 22);
    lv_obj_align(l, LV_ALIGN_BOTTOM_LEFT, 14, -8);
    return b;
}
static void r_encher_busca(bsit_t sit, int n)
{
    static achada_t a;
    lv_obj_clean(s_r_b_lista);
    lv_obj_scroll_to_y(s_r_b_lista, 0, LV_ANIM_OFF);
    for (int i = 0; i < n && busca_ler(i, &a); i++) r_linha2(s_r_b_lista, a.nome, a.info, i, r_achada);
    if (!n) r_vazio(s_r_b_lista, sit == B_PROCURA ? "Procurando…" : sit == B_FALHOU ? "A busca não respondeu. Veja a internet e tente de novo." :
                    sit == B_FEITA ? "Não achei nenhuma. Tente só uma palavra ou outro país." : "Escreva o nome da rádio ou um estilo, como sertanejo.");
}
static lv_obj_t *r_campo(lv_obj_t *t, int x, int y, int w, int max)
{
    lv_obj_t *a = lv_textarea_create(t);
    lv_textarea_set_one_line(a, true);
    lv_textarea_set_max_length(a, max);
    lv_obj_set_pos(a, x, y);
    lv_obj_set_size(a, w, 54);
    lv_obj_set_style_text_font(a, &gb_font_24, 0);
    lv_obj_set_style_bg_color(a, COR_CARTAO, 0);
    lv_obj_set_style_text_color(a, COR_TEXTO, 0);
    lv_obj_set_style_border_color(a, COR_DESTAQUE, 0);
    return a;
}
static lv_obj_t *r_teclas(lv_obj_t *t, lv_obj_t *ta, lv_event_cb_t pronto)
{
    lv_obj_t *kb = lv_keyboard_create(t);
    lv_obj_set_size(kb, 800, 312);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_text_font(kb, &lv_font_montserrat_20, 0);
    lv_keyboard_set_textarea(kb, ta);
    lv_obj_add_event_cb(kb, pronto, LV_EVENT_READY, NULL);
    return kb;
}
static void r_criar_busca(void)
{
    s_r_busca_t = tela_nova();
    botao_voltar(s_r_busca_t, r_voltar_lista);
    s_r_pais = num_ler("pais", 0);
    if (s_r_pais < 0 || s_r_pais > 6) s_r_pais = 0;
    s_r_b_ta = r_campo(s_r_busca_t, 182, 9, 296, 27);
    lv_textarea_set_placeholder_text(s_r_b_ta, "Nome ou estilo");
    lv_obj_add_event_cb(s_r_b_ta, r_escrever, LV_EVENT_CLICKED, NULL);
    s_r_b_pais = lv_obj_get_child(botao(s_r_busca_t, &gb_font_18, r_p_nome[s_r_pais], 130, 52, r_pais_cb), 0);
    lv_obj_align(lv_obj_get_parent(s_r_b_pais), LV_ALIGN_TOP_LEFT, 494, 10);
    lv_obj_t *b = botao(s_r_busca_t, &gb_font_24, "Procurar", 140, 52, r_procurar);
    lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -16, 10);
    s_r_b_lista = r_rolar(s_r_busca_t, 78, 400);
    s_r_b_kb = r_teclas(s_r_busca_t, s_r_b_ta, r_procurar);
    r_teclado(true);
}

// ---------------------------------------------------------------- equalizador
static int8_t s_eq_v[EQ_N];
static lv_obj_t *s_eq_s[EQ_N], *s_eq_l[EQ_N];
static void r_eq_por(int i, int v, bool guardar)
{
    char t[8], k[5] = {'e', 'q', (char)('0' + i)};
    s_eq_v[i] = v;
    dsp_eq(i, v);
    snprintf(t, sizeof t, v > 0 ? "+%d" : "%d", v);
    r_por(s_eq_l[i], t);
    if (guardar) num_gravar(k, v);
}
static void r_eq_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    r_eq_por(i, lv_slider_get_value(s_eq_s[i]), lv_event_get_code(e) == LV_EVENT_RELEASED);
}
static void r_eq_pronto(int n)
{
    static const int8_t g[6][EQ_N] = {{0, 0, 0, 0, 0}, {3, 1, 2, 4, 3}, {-6, -1, 4, 5, 0}, {8, 5, 0, 0, 1}, {0, 0, 0, 4, 8}, {4, 1, -2, -5, -8}};
    if (n < 0 || n > 5) return;
    for (int i = 0; i < EQ_N; i++) { lv_slider_set_value(s_eq_s[i], g[n][i], LV_ANIM_OFF); r_eq_por(i, g[n][i], true); }
}
static void r_eq_pronto_cb(lv_event_t *e) { r_eq_pronto((int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e))); }
// da página do telefone (outra tarefa). A tela ainda pode não existir nos primeiros instantes.
void ui_eq_ler(int8_t v[EQ_N]) { memcpy(v, s_eq_v, EQ_N); }
void ui_eq(int i, int v, bool guardar)
{
    if (i < 0 || i >= EQ_N || !lvgl_glue_lock(500)) return;
    v = LV_CLAMP(-10, v, 10);
    if (s_eq_s[i]) {
        if (!lv_slider_is_dragged(s_eq_s[i])) lv_slider_set_value(s_eq_s[i], v, LV_ANIM_OFF);
        r_eq_por(i, v, guardar);
    }
    lvgl_glue_unlock();
}
void ui_eq_pronto(int n)
{
    if (!lvgl_glue_lock(500)) return;
    if (s_eq_s[EQ_N - 1]) r_eq_pronto(n);
    lvgl_glue_unlock();
}
static void r_criar_eq(void)
{
    static const char *const f[EQ_N] = {"100 Hz", "300 Hz", "1 kHz", "3 kHz", "10 kHz"};
    static const char *const n[6] = {"Normal", "Viola", "Voz", "Graves", "Agudos", "Noite"};
    lv_obj_t *t = s_r_eq_t = tela_nova();
    botao_voltar(t, r_voltar);
    lv_obj_align(rotulo(t, &gb_font_34, COR_TEXTO, "Equalizador"), LV_ALIGN_TOP_MID, 0, 14);
    for (int i = 0; i < EQ_N; i++) {
        char k[5] = {'e', 'q', (char)('0' + i)};
        int x = 30 + i * 92, v = num_ler(k, 0);
        lv_obj_t *l = s_eq_l[i] = rotulo(t, &gb_font_24, COR_DESTAQUE, "");
        lv_obj_set_width(l, 84);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(l, x, 84);
        lv_obj_t *b = s_eq_s[i] = r_barra(t, 20, 256, -10, 10, v);
        lv_obj_set_pos(b, x + 32, 136);
        lv_bar_set_mode(b, LV_BAR_MODE_SYMMETRICAL);
        lv_obj_add_event_cb(b, r_eq_cb, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)i);
        lv_obj_add_event_cb(b, r_eq_cb, LV_EVENT_RELEASED, (void *)(intptr_t)i);
        l = rotulo(t, &gb_font_18, COR_FRACO, f[i]);
        lv_obj_set_width(l, 84);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(l, x, 418);
        r_eq_por(i, v, false);
    }
    for (int i = 0; i < 6; i++) {
        lv_obj_t *b = botao(t, &gb_font_24, n[i], 130, 104, r_eq_pronto_cb);
        lv_obj_set_pos(b, 506 + i % 2 * 142, 88 + i / 2 * 118);
        lv_obj_set_user_data(b, (void *)(intptr_t)i);
    }
}

// ---------------------------------------------------------------- Bluetooth: aparelhos que a ESP32 vê
static lv_obj_t *s_r_bt_s, *s_r_bt_l;
static aparelho_t s_r_ap;
static void r_bt_procurar(lv_event_t *e)
{
    (void)e;
    int sit;
    unsigned v;
    bts_estado(&v, &sit);
    if (bts_sabe() && sit != BTS_LIGAR) bts_procurar();
}
static void r_ver_bt(lv_event_t *e) { (void)e; s_r_v_bt = ~0u; ir_para(s_r_bt_t, true); r_bt_procurar(NULL); }
static void r_bt_sim(void) { bts_ligar(&s_r_ap); }
static void r_bt_escolher(lv_event_t *e)
{
    int sit;
    unsigned v;
    char t[110];
    bts_estado(&v, &sit);
    if (sit == BTS_LIGAR || !bts_ler((int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e)), &s_r_ap) || (s_r_ap.flags & BTA_ATUAL)) return;
    snprintf(t, sizeof t, "Passar o som para %s?", s_r_ap.nome[0] ? s_r_ap.nome : "este aparelho");
    confirmar("Bluetooth", t, r_bt_sim);
}
static void r_bt_diz(char *t, size_t n)
{
    int sit;
    unsigned v;
    const char *no = lig_nome();
    int k = bts_estado(&v, &sit);
    if (!radionet_esp_bluetooth()) snprintf(t, n, "A ESP32 está escolhida como ponte do tacógrafo.");
    else if (!lig_ha()) snprintf(t, n, "A ESP32 não responde. Veja os fios e o programa dela.");
    else if (!bts_sabe()) snprintf(t, n, "O programa da ESP32 é antigo: grave a plaquinha 0.5.0.");
    else if (sit == BTS_PROCURA) snprintf(t, n, "Procurando… O som pode falhar um pouco.");
    else if (sit == BTS_LIGAR) snprintf(t, n, "Ligando a %s…", s_r_ap.nome[0] ? s_r_ap.nome : "esse aparelho");
    else if (sit == BTS_FALHOU) snprintf(t, n, "Não deu. Ponha o aparelho em modo de emparelhar.");
    else if (lig_bluetooth()) snprintf(t, n, "Ligado a %s", no[0] ? no : "um aparelho");
    else snprintf(t, n, "%s", k ? "Toque num aparelho para ligar." : "Não achei nenhum aparelho.");
}
static void r_atualizar_bt(void)
{
    char t[120], x[60];
    int sit, n;
    unsigned v;
    r_bt_diz(t, sizeof t);
    r_por(s_r_bt_s, t);
    n = bts_estado(&v, &sit);
    if (bts_sabe() && sit == BTS_NADA && lig_ha()) { bts_procurar(); return; }
    v = v * 2 + lig_bluetooth();
    if (v == s_r_v_bt) return;
    s_r_v_bt = v;
    lv_obj_clean(s_r_bt_l);
    for (int som = 1; som >= 0; som--)
        for (int i = 0; i < n; i++) {
            aparelho_t a;
            if (!bts_ler(i, &a) || ((a.flags & BTA_SOM) != 0) != som) continue;
            if (!a.nome[0]) {
                if (!som) continue;
                snprintf(a.nome, sizeof a.nome, "Aparelho %02X:%02X:%02X", a.bda[3], a.bda[4], a.bda[5]);
            }
            snprintf(x, sizeof x, "%s%s", a.flags & BTA_ATUAL ? "Ligado agora" : a.flags & BTA_CONHECIDO ? "Já emparelhado" : som ? "Aparelho de som" : "Outro aparelho",
                     a.sinal <= -127 ? "" : a.sinal > -62 ? ", sinal forte" : a.sinal > -75 ? ", sinal médio" : ", sinal fraco");
            lv_obj_t *b = r_linha2(s_r_bt_l, a.nome, x, i, r_bt_escolher);
            if (a.flags & BTA_ATUAL) {
                lv_obj_set_style_border_width(b, 3, 0);
                lv_obj_set_style_border_color(b, COR_DESTAQUE, 0);
            }
        }
}
static void r_criar_bt(void)
{
    s_r_bt_t = tela_nova();
    botao_voltar(s_r_bt_t, r_voltar);
    lv_obj_align(rotulo(s_r_bt_t, &gb_font_34, COR_TEXTO, "Bluetooth"), LV_ALIGN_TOP_MID, 0, 14);
    lv_obj_t *b = botao(s_r_bt_t, &gb_font_24, "Procurar", 150, 52, r_bt_procurar);
    lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -16, 10);
    s_r_bt_s = rotulo(s_r_bt_t, &gb_font_24, COR_FRACO, "");
    lv_obj_set_pos(s_r_bt_s, 22, 76);
    s_r_bt_l = r_rolar(s_r_bt_t, 118, 356);
}

// ---------------------------------------------------------------- controle pelo telefone
static lv_obj_t *s_ctl_qr, *s_ctl_txt, *s_ctl_ip, *s_ctl_cod, *s_ctl_b;
static char s_ctl_qr_txt[48];
static void r_atualizar_ctl(void)
{
    char ip[20] = "", c[7], t[48] = "";
    bool sim = controle_ligado(), ha = sim && controle_ip(ip, sizeof ip);
    controle_codigo(c);
    if (ha) snprintf(t, sizeof t, "http://%s/#%s", ip, c);
    if (strcmp(t, s_ctl_qr_txt)) {
        strcpy(s_ctl_qr_txt, t);
        if (ha) lv_qrcode_update(s_ctl_qr, t, strlen(t));
    }
    mostrar(s_ctl_qr, ha);
    r_por(s_ctl_txt, !sim ? "Desligado. Ligue para comandar a rádio pelo telefone ou pelo computador." : !ha ? "À espera do Wi-Fi…" :
          "Com o telefone na mesma rede, aponte a câmera ao código. No computador, escreva o endereço:");
    snprintf(t, sizeof t, ha ? "http://%s" : "", ip);
    r_por(s_ctl_ip, t);
    snprintf(t, sizeof t, ha ? "Código: %s" : "", c);
    r_por(s_ctl_cod, t);
    r_por(s_ctl_b, sim ? "Desligar" : "Ligar");
}
static void r_ctl_cb(lv_event_t *e) { (void)e; controle_ligar(!controle_ligado()); r_atualizar_ctl(); }
static void r_ctl_novo_sim(void) { controle_novo_codigo(); r_atualizar_ctl(); }
static void r_ctl_novo(lv_event_t *e) { (void)e; confirmar("Trocar o código", "Os telefones que já entraram\ntêm de ler o código novo.", r_ctl_novo_sim); }
static void r_ver_ctl(lv_event_t *e)
{
    (void)e;
    if (controle_novo()) controle_ligar(true);
    r_atualizar_ctl();
    ir_para(s_r_ctl_t, true);
}
static void r_criar_ctl(void)
{
    lv_obj_t *t = s_r_ctl_t = tela_nova();
    botao_voltar(t, r_voltar_aj);
    lv_obj_align(rotulo(t, &gb_font_34, COR_TEXTO, "Controle pelo telefone"), LV_ALIGN_TOP_MID, 40, 14);
    s_ctl_txt = rotulo(t, &gb_font_24, COR_FRACO, "");
    lv_obj_set_width(s_ctl_txt, 420);
    lv_obj_set_pos(s_ctl_txt, 24, 90);
    s_ctl_ip = rotulo(t, &gb_font_34, COR_TEXTO, "");
    lv_obj_set_pos(s_ctl_ip, 24, 236);
    s_ctl_cod = rotulo(t, &gb_font_34, COR_DESTAQUE, "");
    lv_obj_set_pos(s_ctl_cod, 24, 288);
    s_ctl_qr = lv_qrcode_create(t, 300, lv_color_black(), lv_color_white());
    lv_obj_set_style_border_color(s_ctl_qr, lv_color_white(), 0);
    lv_obj_set_style_border_width(s_ctl_qr, 14, 0);
    lv_obj_align(s_ctl_qr, LV_ALIGN_TOP_RIGHT, -24, 90);
    lv_obj_add_flag(s_ctl_qr, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *b = botao(t, &gb_font_24, "", 180, 64, r_ctl_cb);
    lv_obj_set_pos(b, 24, 384);
    s_ctl_b = lv_obj_get_child(b, 0);
    b = botao(t, &gb_font_24, "Novo código", 180, 64, r_ctl_novo);
    lv_obj_set_pos(b, 218, 384);
}

// ---------------------------------------------------------------- código da lista e chave do dono
static lv_obj_t *s_cod_tit, *s_cod_ta;
static bool s_cod_chave;
static void r_cod_ok(lv_event_t *e)
{
    (void)e;
    char c[28], ant[24];
    int n = 0;
    for (const char *p = lv_textarea_get_text(s_cod_ta); *p && n < 27; p++) if (isalnum((unsigned char)*p)) c[n++] = toupper((unsigned char)*p);
    c[n] = 0;
    const char *mau = NULL;
    if (s_cod_chave) {
        if (n && n < 8) mau = "Faltam letras na chave";
        else if (!chave_guardar(c)) mau = "Não deu para guardar";
        else dono_mudou();
    } else {
        lista_codigo(ant, sizeof ant);
        if (n < 12 || n > 22) mau = n < 12 ? "Faltam letras no código" : "O código tem letras a mais";
        else if (!lista_guardar_codigo(c)) mau = "Não deu para guardar";
        else {
            if (strcmp(ant, c)) { chave_guardar(""); dono_mudou(); }   // a chave é de um código: muda com ele
            radio_atualizar_lista();
        }
    }
    if (mau) { lv_label_set_text(s_cod_tit, mau); lv_obj_set_style_text_color(s_cod_tit, COR_VERMELHO, 0); return; }
    ir_para(s_r_aj_t, false);
}
static void r_pedir(bool chave)
{
    char c[24] = "";
    s_cod_chave = chave;
    if (!chave) lista_codigo(c, sizeof c);
    lv_textarea_set_text(s_cod_ta, c);
    lv_label_set_text(s_cod_tit, chave ? "Chave do dono da lista" : "Código da lista do app WebRádio");
    lv_obj_set_style_text_color(s_cod_tit, COR_TEXTO, 0);
    ir_para(s_r_cod_t, true);
}
static void r_pedir_cod(lv_event_t *e) { (void)e; r_pedir(false); }
static void r_pedir_chave(lv_event_t *e) { (void)e; r_pedir(true); }
static void r_criar_cod(void)
{
    s_r_cod_t = tela_nova();
    botao_voltar(s_r_cod_t, r_voltar_aj);
    s_cod_tit = rotulo(s_r_cod_t, &gb_font_24, COR_TEXTO, "");
    lv_obj_align(s_cod_tit, LV_ALIGN_TOP_LEFT, 186, 22);
    s_cod_ta = r_campo(s_r_cod_t, 16, 80, 580, 34);
    lv_obj_t *b = botao(s_r_cod_t, &gb_font_24, "Guardar", 170, 56, r_cod_ok);
    lv_obj_set_style_bg_color(b, COR_DESTAQUE, 0);
    lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -16, 80);
    lv_obj_t *kb = r_teclas(s_r_cod_t, s_cod_ta, r_cod_ok);
    lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_TEXT_UPPER);
}

// ---------------------------------------------------------------- ajustes da rádio
static lv_obj_t *s_aj_cod, *s_aj_dono, *s_aj_bt, *s_aj_ctl, *s_aj_esp, *s_aj_mem;
static void r_saida_cb(lv_event_t *e)
{
    uint16_t i = lv_btnmatrix_get_selected_btn(lv_event_get_target(e));
    if (i > 2) return;
    num_gravar("saida", i);
    lig_saida(i);
}
static void r_baixar_cb(lv_event_t *e) { (void)e; radio_atualizar_lista(); }
static bool s_esp_novo;
static void r_esp_sim(void) { radionet_esp_por(s_esp_novo); esp_restart(); }
static void r_esp_cb(lv_event_t *e)
{
    (void)e;
    s_esp_novo = !radionet_esp_bluetooth();
    confirmar("ESP32 dos fios", s_esp_novo ? "Usar a ESP32 para o Bluetooth da rádio?\nTem de ter o programa da plaquinha.\nO aparelho reinicia."
                                          : "Voltar a usar a ESP32 como ponte do\ntacógrafo? A rádio fica sem Bluetooth.\nO aparelho reinicia.", r_esp_sim);
}
static void r_atualizar_aj(const radio_t *r)
{
    char c[24], t[130];
    int k = 0;
    lista_codigo(c, sizeof c);
    lsit_t s = lista_situacao();
    if (!c[0]) snprintf(t, sizeof t, "Está no app WebRádio, em Sincronizar celulares");
    else {
        for (int i = 0; c[i]; i++) { if (i && i % 4 == 0) t[k++] = '-'; t[k++] = c[i]; }
        snprintf(t + k, sizeof t - k, "\n%s", !g_wifi ? "Sem internet" : r->est == R_LISTA || s == LS_BAIXA ? "Baixando a lista…" :
                 s == LS_NAO_HA ? "Não existe lista com este código" : s == LS_FALHOU ? "A lista não chegou" : "");
        if (s == LS_OK) snprintf(t + k, sizeof t - k, "\n%d rádios", r->n);
    }
    r_por(s_aj_cod, t);
    int d = dono_estado();
    r_por(s_aj_dono, d == 2 ? "É o dono da lista: apaga qualquer rádio" : d == 3 ? "A chave está errada" : d == 1 ? "A confirmar a chave…" : "Só para quem criou a lista");
    r_bt_diz(t, sizeof t);
    r_por(s_aj_bt, t);
    char ip[20];
    if (!controle_ligado()) snprintf(t, sizeof t, "Desligado");
    else if (controle_ip(ip, sizeof ip)) snprintf(t, sizeof t, "http://%s", ip);
    else snprintf(t, sizeof t, "À espera do Wi-Fi…");
    r_por(s_aj_ctl, t);
    if (!radionet_esp_bluetooth()) snprintf(t, sizeof t, "Ponte antiga do tacógrafo");
    else if (lig_ha()) snprintf(t, sizeof t, "Bluetooth da rádio, plaquinha %s", lig_versao());
    else snprintf(t, sizeof t, "Bluetooth da rádio, sem resposta");
    r_por(s_aj_esp, t);
    snprintf(t, sizeof t, "Livre: %u KB, mínimo %u KB", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) / 1024),
             (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) / 1024));
    r_por(s_aj_mem, t);
}
static lv_obj_t *r_linha_b(lv_obj_t *lista, int h, const char *tit, const char *bt, int w, lv_event_cb_t cb)   // devolve a descrição
{
    lv_obj_t *c = linha(lista, h, tit, " "), *d = lv_obj_get_child(c, 1);
    lv_obj_align(lv_obj_get_child(c, 0), LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_align(d, LV_ALIGN_TOP_LEFT, 0, 34);
    lv_obj_set_width(d, 730 - w - 14);
    lv_label_set_long_mode(d, LV_LABEL_LONG_CLIP);
    lv_obj_align(botao(c, &gb_font_24, bt, w, 60, cb), LV_ALIGN_RIGHT_MID, 0, 0);
    return d;
}
static void r_criar_aj(void)
{
    s_r_aj_t = tela_nova();
    botao_voltar(s_r_aj_t, r_voltar);
    lv_obj_align(rotulo(s_r_aj_t, &gb_font_34, COR_TEXTO, "Ajustes da rádio"), LV_ALIGN_TOP_MID, 40, 14);
    lv_obj_t *l = lv_obj_create(s_r_aj_t);
    lv_obj_remove_style_all(l);
    lv_obj_set_size(l, 784, 408);
    lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_flex_flow(l, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(l, 10, 0);
    lv_obj_set_style_pad_left(l, 12, 0);
    lv_obj_set_style_pad_bottom(l, 44, 0);
    lv_obj_set_scroll_dir(l, LV_DIR_VER);
    static const char *sa[] = {"Automática", "Alto-falante", "Bluetooth", ""};
    escolha(linha(l, 92, "Saída da música", "Os avisos saem sempre nos dois"), sa, LV_CLAMP(0, num_ler("saida", 0), 2), 400, r_saida_cb);
    s_aj_bt = r_linha_b(l, 92, "Bluetooth", "Aparelhos", 170, r_ver_bt);
    s_aj_cod = r_linha_b(l, 112, "Código da lista", "Escrever", 170, r_pedir_cod);
    s_aj_dono = r_linha_b(l, 92, "Chave do dono", "Escrever", 170, r_pedir_chave);
    lv_label_set_text(r_linha_b(l, 92, "Lista do app", "Baixar", 170, r_baixar_cb), "Vai buscar as rádios outra vez");
    s_aj_ctl = r_linha_b(l, 92, "Controle pelo telefone", "Abrir", 170, r_ver_ctl);
    s_aj_esp = r_linha_b(l, 92, "ESP32 dos fios", "Mudar", 170, r_esp_cb);
    s_aj_mem = lv_obj_get_child(linha(l, 80, "Memória interna", " "), 1);
}

// ---------------------------------------------------------------- 2 vezes por segundo
static void r_atualizar(lv_timer_t *x)
{
    (void)x;
    radio_t r;
    char t[200];
    bool mau;
    lv_obj_t *ativa = lv_scr_act();
    radio_estado(&r);
    const char *e = r_estado(&r, &mau), *pl = radio_a_tocar() ? LV_SYMBOL_STOP : LV_SYMBOL_PLAY;
    bool toca = radio_a_tocar();
    r_por(s_pn_r_val, toca ? r.nome : "Parada");
    r_por(s_pn_r_tit, !toca ? "Rádio  •  abrir" : r.est == R_TOCAR && !r.musica[0] ? "Rádio  •  no ar" : e);
    lv_obj_set_style_text_color(s_pn_r_tit, toca && mau ? COR_AMARELO : COR_FRACO, 0);
    lv_obj_set_style_text_color(s_pn_r_val, toca ? COR_TEXTO : COR_FRACO, 0);
    r_por(s_pn_r_play, pl);
    r_por(s_r_play, pl);

    if (r.versao_lista != s_r_v_lista || (fav_versao() != s_r_v_fav && r.n)) {
        lv_coord_t y = lv_obj_get_scroll_y(s_r_lista);
        s_r_v_lista = r.versao_lista;
        s_r_v_fav = fav_versao();
        r_por_so();
        r_encher(r.n, r.idx);
        lv_obj_update_layout(s_r_lista);
        lv_obj_scroll_to_y(s_r_lista, y, LV_ANIM_OFF);
    }
    if (r.n && s_r_marcada != r.idx) { r_pintar(s_r_marcada, false); s_r_marcada = r.idx; r_pintar(r.idx, true); }
    int bn;
    unsigned bv;
    bsit_t bs = busca_estado(&bn, &bv);
    if (bv != s_r_v_busca) { s_r_v_busca = bv; r_encher_busca(bs, bn); }
    int foram = nuvem_enviadas();
    if (foram) r_avisar("A lista dos telefones já tem a rádio guardada");

    if (ativa == s_r_bt_t) r_atualizar_bt();
    if (ativa == s_r_ctl_t) r_atualizar_ctl();
    if (ativa == s_r_aj_t) r_atualizar_aj(&r);
    if (ativa != s_r_tela) return;

    r_por(s_r_nome, r.nome[0] ? r.nome : "Rádio");
    if (s_r_msg_ate && esp_timer_get_time() > s_r_msg_ate) s_r_msg_ate = 0;
    r_por(s_r_mus, s_r_msg_ate ? s_r_msg : e);
    lv_obj_set_style_text_color(s_r_mus, mau && !s_r_msg_ate ? COR_AMARELO : COR_DESTAQUE, 0);
    int k = r.avulsa ? snprintf(t, sizeof t, "Achada") : r.n ? snprintf(t, sizeof t, "%d de %d", r.idx + 1, r.n) : snprintf(t, sizeof t, "Rádio de teste");
    if (r.est == R_TOCAR && r.hz) {
        k += snprintf(t + k, sizeof t - k, "  •  %s", r.formato);
        if (r.kbps) snprintf(t + k, sizeof t - k, " %d kbps", r.kbps);
    }
    r_por(s_r_num, t);
    static int era = -1;
    int gu = r.avulsa ? 1 : r.minha ? 2 : 0;
    if (gu != era) {
        era = gu;
        mostrar(s_r_guardar, gu == 1);
        mostrar(s_r_fav, gu != 1);
        mostrar(s_r_tirar, gu == 2);
        lv_obj_set_width(s_r_nome, gu == 1 ? 606 : gu == 2 ? 582 : 664);
    }
    lv_obj_set_style_text_color(lv_obj_get_child(s_r_fav, 0), !r.avulsa && r.n && fav_e(r.idx) ? COR_AMADA : lv_color_hex(0x5A6670), 0);
    int v = radio_volume_atual();
    if (!lv_slider_is_dragged(s_r_vol) && lv_slider_get_value(s_r_vol) != v) { lv_slider_set_value(s_r_vol, v, LV_ANIM_OFF); r_por_vol(v); }
    if (lig_ativa()) snprintf(t, sizeof t, "Som: Bluetooth\n%.24s", lig_nome());
    else if (lig_espera()) snprintf(t, sizeof t, "Som: Bluetooth\n(não ligado)");
    else snprintf(t, sizeof t, "Som:\nalto-falante");
    r_por(s_r_bt, t);
}

static void criar_radio(void)
{
    if (!radionet_ok()) return;   // sem memória para as definições: o cartão diz "Indisponível" e o resto anda
    r_criar_tela();
    r_criar_lista();
    r_criar_busca();
    r_criar_eq();
    r_criar_bt();
    r_criar_ctl();
    r_criar_cod();
    r_criar_aj();
    lv_timer_create(r_barras, 100, NULL);
    lv_timer_create(r_atualizar, 400, NULL);
}
