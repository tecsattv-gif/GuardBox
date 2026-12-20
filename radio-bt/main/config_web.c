// Página de configuração na rede "GuardBox-Radio": http://192.168.4.1
#include "comum.h"
#include "util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char PAG[] =
"<!doctype html><html lang=pt><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
"<title>GuardBox Rádio</title><style>body{font:17px sans-serif;background:#12161c;color:#eee;max-width:460px;margin:auto;padding:18px}"
"label{display:block;margin:16px 0 6px;font-weight:bold}input,select,button{width:100%;box-sizing:border-box;padding:13px;font-size:17px;border-radius:9px;border:1px solid #566;background:#1d242d;color:#eee}"
"button{background:#1b8f4d;border:0;margin-top:22px;font-weight:bold}small{color:#b4bcc6;line-height:1.4;display:block;margin-top:5px}"
".r{display:flex;justify-content:space-between;padding:12px;margin-top:6px;border-radius:9px;background:#1d242d;border:1px solid #566}.r.s{border-color:#1b8f4d;background:#173323}</style>"
"<h2>GuardBox Rádio</h2><form method=post action=/guardar>"
"<label for=s>Nome do Wi-Fi (hotspot do celular)</label><input id=s name=s list=w maxlength=32 required autocapitalize=off autocomplete=off><datalist id=w></datalist>"
"<button type=button id=bw style='background:#2d5d8a;margin-top:10px'>🔍 Buscar redes Wi-Fi</button><div id=lw></div>"
"<small>Toque numa rede para escolher, ou escreva o nome igual ao celular. Só aparecem redes de 2,4 GHz: se o hotspot não aparecer, mude-o para 2,4 GHz e busque de novo.</small>"
"<label for=p>Senha do Wi-Fi</label><input id=p name=p maxlength=64 autocapitalize=off autocomplete=off>"
"<label for=c>Código da lista do app WebRádio</label><input id=c name=c maxlength=24 autocapitalize=characters autocomplete=off>"
"<small>No app: Configurações &gt; Geral &gt; Sincronizar celulares. Com o código, as rádios são as do app e trocam-se com ▶| e |◀ no rádio do caminhão.</small>"
"<label for=u>Rádio sem lista (opcional)</label><input id=u name=u maxlength=159><small>Só se não usar o código: endereço que começa por http://</small>"
"<h3 style='margin-top:30px'>Bluetooth</h3><small>Ligado a: <b id=a>nenhum</b></small>"
"<label style='font-weight:normal;display:flex;gap:10px;align-items:center'><input type=checkbox id=e name=e value=1 style='width:26px;height:26px'>Esquecer este e ligar a outro</label>"
"<div id=x style='display:none'><label for=b>Nome do aparelho novo</label><input id=b name=b list=v maxlength=32 autocapitalize=off autocomplete=off><datalist id=v></datalist>"
"<small>Basta uma parte do nome, por exemplo JBL. Deixe vazio para voltar ao rádio Pioneer do caminhão. Ponha o aparelho em modo de emparelhar antes de guardar. PIN 0000, se pedir.</small></div>"
"<button>Guardar e ligar</button></form><script>"
"const q=i=>document.getElementById(i),op=(l,n)=>{let o=document.createElement('option');o.value=n;q(l).append(o)};"
"q('e').onchange=()=>q('x').style.display=q('e').checked?'block':'none';"
"const sn=r=>r>-60?'▂▄▆█':r>-70?'▂▄▆':r>-80?'▂▄':'▂',"
"mw=l=>{q('w').innerHTML='';l.forEach(x=>op('w',x.n))},"
"lw=l=>{let d=q('lw');d.innerHTML='';if(!l.length){d.innerHTML='<small>Nenhuma rede encontrada. Ligue o hotspot em 2,4 GHz e busque de novo.</small>';return}"
"l.forEach(x=>{let e=document.createElement('div');e.className='r'+(x.n==q('s').value?' s':'');e.textContent=(x.l?'🔒 ':'')+x.n;"
"let f=document.createElement('span');f.textContent=sn(x.r);e.append(f);e.onclick=()=>{q('s').value=x.n;lw(l);q('p').focus()};d.append(e)})};"
"q('bw').onclick=()=>{let b=q('bw');b.disabled=1;b.textContent='A buscar... (uns 3 segundos)';"
"fetch('/redes').then(r=>r.json()).then(l=>{mw(l);lw(l)}).catch(()=>{q('lw').innerHTML='<small>Falhou. Confirme que o celular continua na rede GuardBox-Radio e toque de novo.</small>'})"
".finally(()=>{b.disabled=0;b.textContent='🔍 Buscar redes Wi-Fi'})};"
"fetch('/dados').then(r=>r.json()).then(d=>{q('u').value=d.u;q('s').value=d.s;q('c').value=d.c;q('b').value=d.b;if(d.a)q('a').textContent=d.a;mw(d.w);d.v.forEach(n=>op('v',n))});"
"</script></html>";

#define REDES_MAX 1400
static char *s_redes;   // só existe no modo de configuração

// registo das ligações, para perceber falhas na placa
static esp_err_t abriu(httpd_handle_t h, int s)
{
    ESP_LOGI("pagina", "ligação %d aberta (memória %u)", s, (unsigned)esp_get_free_heap_size());
    return ESP_OK;
}

static void fechou(httpd_handle_t h, int s)
{
    ESP_LOGI("pagina", "ligação %d fechada", s);
    close(s);
}

// procura as redes à volta e guarda-as em s_redes como [{"n":nome,"r":sinal,"l":senha?}]
// (busca curta em cada canal, para a rede GuardBox-Radio não cair ao celular)
static void buscar_redes(void)
{
    wifi_scan_config_t sc = {.show_hidden = false, .scan_type = WIFI_SCAN_TYPE_ACTIVE,
                             .scan_time.active = {.min = 60, .max = 120}};
    size_t k = 0;
    s_redes[k++] = '[';
    if (esp_wifi_scan_start(&sc, true) == ESP_OK) {
        uint16_t n = 20;
        wifi_ap_record_t *v = calloc(n, sizeof *v);
        if (v && esp_wifi_scan_get_ap_records(&n, v) == ESP_OK) {
            for (int i = 0; i < n; i++) {   // já vêm do sinal mais forte para o mais fraco
                char t[70];
                bool rep = !v[i].ssid[0];
                for (int j = 0; j < i && !rep; j++) rep = !strcmp((char *)v[i].ssid, (char *)v[j].ssid);
                if (rep || !json_txt((char *)v[i].ssid, t, sizeof t)) continue;
                if (k + strlen(t) + 30 > REDES_MAX) break;
                k += snprintf(s_redes + k, REDES_MAX - k, "%s{\"n\":\"%s\",\"r\":%d,\"l\":%d}", k > 1 ? "," : "", t,
                              v[i].rssi, v[i].authmode != WIFI_AUTH_OPEN);
            }
        } else
            esp_wifi_clear_ap_list();
        free(v);
    }
    snprintf(s_redes + k, REDES_MAX - k, "]");
    ESP_LOGI("pagina", "busca de redes: %s", s_redes);
}

static esp_err_t h_redes(httpd_req_t *r)
{
    buscar_redes();
    httpd_resp_set_type(r, "application/json");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    return httpd_resp_sendstr(r, s_redes);
}

static esp_err_t h_pag(httpd_req_t *r)
{
    ESP_LOGI("pagina", "pedido da página");
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    return httpd_resp_send(r, PAG, HTTPD_RESP_USE_STRLEN);
}

// nomes vistos na última procura de Bluetooth, como lista JSON
static void vistos_json(char *o, size_t max)
{
    char v[300], t[90];
    size_t k = 0;
    nvs_txt_ler("bt_vistos", v, sizeof v);
    o[k++] = '[';
    for (char *l = strtok(v, "\n"); l; l = strtok(NULL, "\n")) {
        if (!json_txt(l, t, sizeof t) || k + strlen(t) + 5 > max) continue;
        k += snprintf(o + k, max - k, "%s\"%s\"", k > 1 ? "," : "", t);
    }
    snprintf(o + k, max - k, "]");
}

static esp_err_t h_dados(httpd_req_t *r)
{
    const size_t M = 2800;
    char *o = malloc(M);
    if (!o) return httpd_resp_send_500(r);
    char u[330], s[70], c[24], bn[33], b[70], at[40], a[90], v[400];
    json_txt(g_cfg.url, u, sizeof u);
    json_txt(g_cfg.ssid, s, sizeof s);
    lista_codigo(c, sizeof c);
    nvs_txt_ler("bt_nome", bn, sizeof bn);
    json_txt(bn, b, sizeof b);
    nvs_txt_ler("bt_atual", at, sizeof at);
    if (!at[0] && g_cfg.tem_bda) snprintf(at, sizeof at, "%02X:%02X:%02X:%02X:%02X:%02X", g_cfg.bda[0], g_cfg.bda[1], g_cfg.bda[2], g_cfg.bda[3], g_cfg.bda[4], g_cfg.bda[5]);
    json_txt(at, a, sizeof a);
    vistos_json(v, sizeof v);
    snprintf(o, M, "{\"u\":\"%s\",\"s\":\"%s\",\"c\":\"%s\",\"b\":\"%s\",\"a\":\"%s\",\"v\":%s,\"w\":%s}", u, s, c, b, a, v, s_redes);
    httpd_resp_set_type(r, "application/json");
    esp_err_t e = httpd_resp_sendstr(r, o);
    free(o);
    return e;
}

static void reiniciar(void *x) { vTaskDelay(pdMS_TO_TICKS(1500)); esp_restart(); }

static esp_err_t h_guardar(httpd_req_t *r)
{
    static char *c;   // fica reservado: a seguir reinicia
    int n = 0;
    if (!c && !(c = malloc(1400))) return httpd_resp_send_500(r);
    if (r->content_len >= 1400) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "grande demais");
    while (n < (int)r->content_len) {
        int k = httpd_req_recv(r, c + n, r->content_len - n);
        if (k <= 0) return ESP_FAIL;
        n += k;
    }
    c[n] = 0;
    cfg_t g = g_cfg;
    char senha[65], cod[40], esq[4], bnome[33];
    url_t u;
    form_campo(c, "s", g.ssid, sizeof g.ssid);
    form_campo(c, "p", senha, sizeof senha);
    form_campo(c, "u", g.url, sizeof g.url);
    form_campo(c, "c", cod, sizeof cod);
    form_campo(c, "e", esq, sizeof esq);
    form_campo(c, "b", bnome, sizeof bnome);
    if (!g.url[0]) strcpy(g.url, URL_PADRAO);
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    if (!g.ssid[0] || !url_ler(g.url, &u) || (senha[0] && strlen(senha) < 8) || !lista_guardar_codigo(cod))
        return httpd_resp_sendstr(r, "<meta charset=utf-8><meta name=viewport content='width=device-width'><h2>Falta corrigir</h2><p>Confira o nome do Wi-Fi, a senha (8 letras ou mais), o código do app (16 letras e números) e o endereço (http://...).</p><a href=/>Voltar</a>");
    if (cod[0]) { nvs_handle_t h; if (nvs_open("radio", NVS_READWRITE, &h) == ESP_OK) { nvs_set_u8(h, "baixar", 1); nvs_commit(h); nvs_close(h); } }
    strcpy(g.senha, senha);
    g_cfg = g;
    cfg_guardar();
    if (esq[0]) {   // esquecer o aparelho Bluetooth e procurar outro ao reiniciar
        bt_mudar_aparelho(bnome);
        char t[400], nj[70];
        snprintf(nj, sizeof nj, "%s", bnome);   // só como texto na página
        for (char *p = nj; *p; p++) if (*p == '<' || *p == '>' || *p == '&') *p = ' ';
        snprintf(t, sizeof t, "<meta charset=utf-8><meta name=viewport content='width=device-width'><h2>Guardado</h2><p>A ESP32 vai reiniciar, esquecer o aparelho antigo e procurar <b>%s</b>.</p><p>Ligue o hotspot do celular e deixe o aparelho novo em modo de emparelhar. Se pedir PIN, é 0000.</p>",
                 bnome[0] ? nj : "o rádio Pioneer do caminhão");
        httpd_resp_sendstr(r, t);
    } else
        httpd_resp_sendstr(r, "<meta charset=utf-8><meta name=viewport content='width=device-width'><h2>Guardado</h2><p>A ESP32 vai reiniciar. Ligue o hotspot do celular e procure &quot;GuardBox Radio&quot; no Bluetooth do rádio do caminhão.</p>");
    xTaskCreate(reiniciar, "rst", 2048, NULL, 3, NULL);
    return ESP_OK;
}

void config_web_iniciar(void)
{
    // redes à volta, só para ajudar a escrever o nome
    s_redes = calloc(1, REDES_MAX);
    if (!s_redes) abort();
    strcpy(s_redes, "[]");
    esp_wifi_set_mode(WIFI_MODE_APSTA);
    wifi_config_t a = {.ap = {.ssid = AP_NOME, .password = AP_SENHA, .channel = 6, .max_connection = 2, .authmode = WIFI_AUTH_WPA2_PSK}};
    esp_wifi_set_config(WIFI_IF_AP, &a);
    ESP_ERROR_CHECK(esp_wifi_start());
    buscar_redes();
    httpd_handle_t h = NULL;
    httpd_config_t c = HTTPD_DEFAULT_CONFIG();
    c.stack_size = 6144;
    c.max_open_sockets = 4;
    c.lru_purge_enable = true;
    c.open_fn = abriu;
    c.close_fn = fechou;
    c.recv_wait_timeout = c.send_wait_timeout = 15;
    ESP_ERROR_CHECK(httpd_start(&h, &c));
    const httpd_uri_t us[] = {
        {.uri = "/", .method = HTTP_GET, .handler = h_pag},
        {.uri = "/dados", .method = HTTP_GET, .handler = h_dados},
        {.uri = "/guardar", .method = HTTP_POST, .handler = h_guardar},
        {.uri = "/redes", .method = HTTP_GET, .handler = h_redes},
    };
    for (int i = 0; i < 4; i++) httpd_register_uri_handler(h, &us[i]);
    ESP_LOGI("config", "CONFIGURAR: ligue o celular ao Wi-Fi \"%s\" (senha %s) e abra http://192.168.4.1", AP_NOME, AP_SENHA);
}
