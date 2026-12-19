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
"button{background:#1b8f4d;border:0;margin-top:22px;font-weight:bold}small{color:#b4bcc6;line-height:1.4;display:block;margin-top:5px}</style>"
"<h2>GuardBox Rádio</h2><form method=post action=/guardar>"
"<label for=s>Nome do Wi-Fi (hotspot do celular)</label><input id=s name=s list=w maxlength=32 required autocapitalize=off autocomplete=off><datalist id=w></datalist>"
"<small>Escreva igual ao celular, com maiúsculas e espaços. Tem de ser 2,4 GHz.</small>"
"<label for=p>Senha do Wi-Fi</label><input id=p name=p maxlength=64 autocapitalize=off autocomplete=off>"
"<label for=c>Código da lista do app WebRádio</label><input id=c name=c maxlength=24 autocapitalize=characters autocomplete=off>"
"<small>No app: Configurações &gt; Geral &gt; Sincronizar celulares. Com o código, as rádios são as do app e trocam-se com ▶| e |◀ no rádio do caminhão.</small>"
"<label for=u>Rádio sem lista (opcional)</label><input id=u name=u maxlength=159><small>Só se não usar o código: endereço que começa por http://</small>"
"<button>Guardar e ligar</button></form><script>"
"const q=i=>document.getElementById(i);fetch('/dados').then(r=>r.json()).then(d=>{q('u').value=d.u;q('s').value=d.s;q('c').value=d.c;d.w.forEach(n=>{let o=document.createElement('option');o.value=n;q('w').append(o)})});"
"</script></html>";

#define REDES_MAX 700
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

static esp_err_t h_pag(httpd_req_t *r)
{
    ESP_LOGI("pagina", "pedido da página");
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    return httpd_resp_send(r, PAG, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t h_dados(httpd_req_t *r)
{
    char *o = malloc(1200);
    if (!o) return httpd_resp_send_500(r);
    char u[330], s[70], c[24];
    json_txt(g_cfg.url, u, sizeof u);
    json_txt(g_cfg.ssid, s, sizeof s);
    lista_codigo(c, sizeof c);
    snprintf(o, 1200, "{\"u\":\"%s\",\"s\":\"%s\",\"c\":\"%s\",\"w\":%s}", u, s, c, s_redes);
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
    char senha[65], cod[40];
    url_t u;
    form_campo(c, "s", g.ssid, sizeof g.ssid);
    form_campo(c, "p", senha, sizeof senha);
    form_campo(c, "u", g.url, sizeof g.url);
    form_campo(c, "c", cod, sizeof cod);
    if (!g.url[0]) strcpy(g.url, URL_PADRAO);
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    if (!g.ssid[0] || !url_ler(g.url, &u) || (senha[0] && strlen(senha) < 8) || !lista_guardar_codigo(cod))
        return httpd_resp_sendstr(r, "<meta charset=utf-8><meta name=viewport content='width=device-width'><h2>Falta corrigir</h2><p>Confira o nome do Wi-Fi, a senha (8 letras ou mais), o código do app (16 letras e números) e o endereço (http://...).</p><a href=/>Voltar</a>");
    if (cod[0]) { nvs_handle_t h; if (nvs_open("radio", NVS_READWRITE, &h) == ESP_OK) { nvs_set_u8(h, "baixar", 1); nvs_commit(h); nvs_close(h); } }
    strcpy(g.senha, senha);
    g_cfg = g;
    cfg_guardar();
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
    if (esp_wifi_scan_start(NULL, true) == ESP_OK) {
        uint16_t n = 10;
        wifi_ap_record_t *v = calloc(n, sizeof *v);
        if (v && esp_wifi_scan_get_ap_records(&n, v) == ESP_OK) {
            size_t k = 0;
            s_redes[k++] = '[';
            for (int i = 0; i < n; i++) {
                char t[70];
                if (!json_txt((char *)v[i].ssid, t, sizeof t)) continue;
                if (k + strlen(t) + 5 > REDES_MAX) break;
                k += snprintf(s_redes + k, REDES_MAX - k, "%s\"%s\"", k > 1 ? "," : "", t);
            }
            snprintf(s_redes + k, REDES_MAX - k, "]");
        }
        free(v);
    }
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
    };
    for (int i = 0; i < 3; i++) httpd_register_uri_handler(h, &us[i]);
    ESP_LOGI("config", "CONFIGURAR: ligue o celular ao Wi-Fi \"%s\" (senha %s) e abra http://192.168.4.1", AP_NOME, AP_SENHA);
}
