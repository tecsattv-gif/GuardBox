#include "util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

bool url_ler(const char *u, url_t *o)
{
    memset(o, 0, sizeof *o);
    if (!strncasecmp(u, "http://", 7)) u += 7;
    else if (!strncasecmp(u, "https://", 8)) { u += 8; o->tls = true; }
    else return false;
    size_t n = strcspn(u, ":/?");
    if (!n || n >= sizeof o->host) return false;
    memcpy(o->host, u, n);
    u += n;
    strcpy(o->porta, o->tls ? "443" : "80");
    if (*u == ':') {
        u++;
        n = strspn(u, "0123456789");
        if (!n || n >= sizeof o->porta) return false;
        memcpy(o->porta, u, n);
        o->porta[n] = 0;
        u += n;
    }
    if (strlen(u) + 2 > sizeof o->cam) return false;
    snprintf(o->cam, sizeof o->cam, "%s%s", *u == '/' ? "" : "/", u);
    return true;
}

void resp_ler(char *cab, resp_t *r)
{
    memset(r, 0, sizeof *r);
    char *sp = strchr(cab, ' ');
    r->codigo = sp ? atoi(sp + 1) : 0;
    r->codec = C_OUTRO;
    for (char *l = strchr(cab, '\n'); l; l = strchr(l, '\n')) {
        l++;
        char v[540];
        size_t n = strcspn(l, "\r\n");
        if (n >= sizeof v) n = sizeof v - 1;
        memcpy(v, l, n);
        v[n] = 0;
        char *d = strchr(v, ':');
        if (!d) continue;
        *d++ = 0;
        while (*d == ' ') d++;
        if (!strcasecmp(v, "content-type")) {
            if (strcasestr(d, "mpegurl") || !strncasecmp(d, "text/", 5)) r->codec = C_TEXTO;
            else if (strcasestr(d, "mpeg") || strcasestr(d, "mp3")) r->codec = C_MP3;
            else if (strcasestr(d, "aac")) r->codec = C_AAC;
        } else if (!strcasecmp(v, "icy-metaint")) {
            r->metaint = atoi(d);
        } else if (!strcasecmp(v, "location")) {
            snprintf(r->local, sizeof r->local, "%s", d);
        }
    }
}

size_t conv(conv_t *c, int taxa, int canais, const int16_t *in, size_t frames,
            size_t *usados, int16_t *out, size_t max_frames)
{
    if (c->taxa != taxa) {
        c->taxa = taxa;
        c->passo = (uint32_t)(((uint64_t)taxa << 16) / 44100);
        c->frac = 0;
        c->ini = false;
    }
    size_t i = 0, k = 0;
    if (!c->ini && frames) {
        c->l = in[0];
        c->r = canais == 2 ? in[1] : in[0];
        c->ini = true;
        i = 1;
    }
    // c->l/r = amostra anterior; in[i] = seguinte; frac = posição entre as duas (16.16)
    while (k < max_frames) {
        while (c->frac >= 65536 && i < frames) {
            c->l = in[i * canais];
            c->r = canais == 2 ? in[i * 2 + 1] : c->l;
            c->frac -= 65536;
            i++;
        }
        if (c->frac >= 65536 || i >= frames) break;
        int32_t l = in[i * canais], r = canais == 2 ? in[i * 2 + 1] : l;
        int32_t f = c->frac >> 1;
        out[k * 2] = (int16_t)(c->l + (((l - c->l) * f) >> 15));
        out[k * 2 + 1] = (int16_t)(c->r + (((r - c->r) * f) >> 15));
        k++;
        c->frac += c->passo;
    }
    *usados = i;
    return k;
}

static int hexa(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    c |= 32;
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

void form_campo(const char *p, const char *nome, char *out, size_t max)
{
    size_t ln = strlen(nome), k = 0;
    out[0] = 0;
    while (p && *p) {
        if (!strncmp(p, nome, ln) && p[ln] == '=') {
            for (p += ln + 1; *p && *p != '&' && k + 1 < max; p++) {
                if (*p == '+') out[k++] = ' ';
                else if (*p == '%' && hexa(p[1]) >= 0 && hexa(p[2]) >= 0) {
                    out[k++] = (char)(hexa(p[1]) * 16 + hexa(p[2]));
                    p += 2;
                } else out[k++] = *p;
            }
            out[k] = 0;
            return;
        }
        p = strchr(p, '&');
        if (p) p++;
    }
}

size_t json_txt(const char *in, char *out, size_t max)
{
    size_t k = 0;
    for (; *in && k + 3 < max; in++) {
        unsigned char c = *in;
        if (c < 32) continue;
        if (c == '"' || c == '\\') out[k++] = '\\';
        out[k++] = c;
    }
    out[k] = 0;
    return k;
}

bool nome_de_radio(const char *n)
{
    static const char *v[] = {"pioneer", "SPH-", "DEH-", "MVH-", "AVH-", "DMH-", "FH-X"};
    for (size_t i = 0; i < sizeof v / sizeof *v; i++) if (strcasestr(n, v[i])) return true;
    return false;
}

// ------------------------------------------------------------ listas .pls / .m3u
bool lista_link(const char *c, char *out, size_t max)
{
    if (strstr(c, "#EXT-X-")) return false;   // HLS: pedaços soltos, não é uma rádio contínua
    for (const char *l = c; l && *l; l = strchr(l, '\n')) {
        while (*l == '\n' || *l == '\r' || *l == ' ' || *l == '\t') l++;
        const char *v = l;
        if (!strncasecmp(v, "file", 4)) {           // .pls: File1=http://...
            const char *ig = strchr(v, '=');
            const char *fim = strchr(v, '\n');
            if (!ig || (fim && ig > fim)) continue;
            v = ig + 1;
        }
        if (!strncasecmp(v, "http://", 7) || !strncasecmp(v, "https://", 8)) {
            size_t n = strcspn(v, "\r\n \t");
            if (n >= max) continue;
            memcpy(out, v, n);
            out[n] = 0;
            return true;
        }
    }
    return false;
}

bool url_tocavel(const char *in, char *out, size_t max)
{
    while (*in == ' ') in++;
    if (strncasecmp(in, "http://", 7) && strncasecmp(in, "https://", 8)) return false;
    if (strcasestr(in, ".m3u8")) return false;
    size_t n = strcspn(in, " \r\n\t");
    if (n >= max || n < 9) return false;
    memcpy(out, in, n);
    out[n] = 0;
    return true;
}

// ------------------------------------------------------------ lista do Firestore
static void lp_bytes_utf8(uint32_t c, char *o, int *k)
{
    if (c < 0x80) o[(*k)++] = (char)c;
    else if (c < 0x800) { o[(*k)++] = 0xC0 | c >> 6; o[(*k)++] = 0x80 | (c & 63); }
    else if (c < 0x10000) { o[(*k)++] = 0xE0 | c >> 12; o[(*k)++] = 0x80 | (c >> 6 & 63); o[(*k)++] = 0x80 | (c & 63); }
    else { o[(*k)++] = 0xF0 | c >> 18; o[(*k)++] = 0x80 | (c >> 12 & 63); o[(*k)++] = 0x80 | (c >> 6 & 63); o[(*k)++] = 0x80 | (c & 63); }
}

// tira os escapes de um texto JSON; devolve -1 no fim do texto ("), senão quantos bytes pôs em o
static int lp_desc(desc_t *d, char c, char *o)
{
    int k = 0;
    if (d->st == 0) {
        if (c == '\\') { d->st = 1; return 0; }
        if (c == '"') return -1;
        o[0] = c;
        return 1;
    }
    if (d->st == 1) {
        d->st = 0;
        switch (c) {
        case 'n': o[0] = '\n'; return 1;
        case 't': o[0] = '\t'; return 1;
        case 'r': o[0] = '\r'; return 1;
        case 'b': case 'f': return 0;
        case 'u': d->st = 2; d->nh = 0; return 0;
        default: o[0] = c; return 1;   // \" \\ \/
        }
    }
    // \uXXXX
    d->h[d->nh++] = c;
    if (d->nh < 4) return 0;
    d->st = 0;
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) { int x = hexa(d->h[i]); if (x < 0) return 0; v = v * 16 + x; }
    if (v >= 0xD800 && v < 0xDC00) { d->alto = v; return 0; }
    if (v >= 0xDC00 && v < 0xE000) {
        if (!d->alto) return 0;
        v = 0x10000 + ((d->alto - 0xD800) << 10) + (v - 0xDC00);
    }
    d->alto = 0;
    lp_bytes_utf8(v, o, &k);
    return k;
}

void lparse_ini(lparse_t *p, radio_cb cb, void *ctx)
{
    memset(p, 0, sizeof *p);
    p->cb = cb;
    p->ctx = ctx;
}

static void copiar(char *d, size_t max, const char *o)   // corta sem partir letras acentuadas
{
    size_t n = strlen(o);
    if (n >= max) {
        n = max - 1;
        while (n && ((unsigned char)o[n] & 0xC0) == 0x80) n--;
    }
    memcpy(d, o, n);
    d[n] = 0;
}

// JSON das rádios: [{"id":"..","name":"..","url":"..",...}, ...]
static void lp_dentro(lparse_t *p, char c)
{
    if (p->em_txt) {
        char o[4];
        int k = lp_desc(&p->dentro, c, o);
        if (k < 0) {
            p->em_txt = false;
            p->val[p->nv] = 0;
            if (p->e_chave) copiar(p->chave, sizeof p->chave, p->cheio ? "" : p->val);
            else if (p->prof == 2 && !strcmp(p->chave, "name")) copiar(p->nome, sizeof p->nome, p->val);
            else if (p->prof == 2 && !strcmp(p->chave, "id")) copiar(p->id, sizeof p->id, p->cheio ? "" : p->val);
            else if (p->prof == 2 && !strcmp(p->chave, "url")) copiar(p->url, sizeof p->url, p->cheio ? "" : p->val);
            return;
        }
        for (int i = 0; i < k; i++) {
            if (p->nv + 1 < sizeof p->val) p->val[p->nv++] = o[i];
            else p->cheio = true;
        }
        return;
    }
    switch (c) {
    case '"':
        p->em_txt = true;
        p->e_chave = p->espera_chave;
        p->nv = 0;
        p->cheio = false;
        memset(&p->dentro, 0, sizeof p->dentro);
        break;
    case '{':
        p->prof++;
        p->espera_chave = true;
        if (p->prof == 2) { p->nome[0] = p->url[0] = p->id[0] = 0; }
        break;
    case '[': p->prof++; p->espera_chave = false; break;
    case ']': p->prof--; break;
    case '}':
        if (p->prof == 2 && p->url[0] && p->cb) p->cb(p->ctx, p->nome, p->url);
        p->prof--;
        p->espera_chave = false;
        break;
    case ':': p->espera_chave = false; break;
    case ',': p->espera_chave = true; break;   // dentro de [ ] não importa: lá não há chaves
    default: break;
    }
}

void lparse_dar(lparse_t *p, const char *d, size_t n)
{
    static const char *const proc[2] = {"\"dados\"", "\"stringValue\""};
    for (size_t i = 0; i < n; i++) {
        char c = d[i];
        if (p->fase < 2) {   // procura "dados" e depois "stringValue"
            const char *a = proc[p->fase];
            if (c == a[p->casa]) { if (!a[++p->casa]) { p->fase++; p->casa = 0; } }
            else p->casa = c == a[0];
        } else if (p->fase == 2) {   // até às aspas que abrem o texto
            if (c == '"') { p->fase = 3; memset(&p->fora, 0, sizeof p->fora); }
            else if (c != ':' && c != ' ' && c != '\n' && c != '\r' && c != '\t') { p->fase = 1; p->casa = 0; }
        } else if (p->fase == 3) {
            char o[4];
            int k = lp_desc(&p->fora, c, o);
            if (k < 0) { p->fase = 4; continue; }
            for (int j = 0; j < k; j++) lp_dentro(p, o[j]);
        }
    }
}

// ------------------------------------------------------------ metadados ICY
void icy_ini(icy_t *c, int metaint)
{
    memset(c, 0, sizeof *c);
    c->metaint = metaint > 0 && metaint < 65536 ? metaint : 0;
    c->conta = c->metaint;
}

static void icy_bloco(icy_t *c)
{
    c->meta[c->nmeta] = 0;
    const char *a = strstr(c->meta, "StreamTitle='");
    if (!a) return;
    a += 13;
    const char *f = strstr(a, "';");
    if (!f) f = strrchr(a, '\'');
    if (!f) f = a + strlen(a);
    char t[sizeof c->titulo];
    size_t n = f - a;
    if (n >= sizeof t) { n = sizeof t - 1; while (n && ((unsigned char)a[n] & 0xC0) == 0x80) n--; }
    memcpy(t, a, n);
    t[n] = 0;
    if (strcmp(t, c->titulo)) { strcpy(c->titulo, t); c->novo = true; }
}

size_t icy_filtrar(icy_t *c, uint8_t *b, size_t n)
{
    if (!c->metaint) return n;
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        if (c->em_bloco) {
            if (c->falta < 0) {   // byte do tamanho
                c->falta = b[i] * 16;
                c->nmeta = 0;
                if (!c->falta) { c->em_bloco = false; c->conta = c->metaint; }
                continue;
            }
            if (c->nmeta < (int)sizeof c->meta - 1) c->meta[c->nmeta++] = (char)b[i];
            if (--c->falta == 0) { icy_bloco(c); c->em_bloco = false; c->conta = c->metaint; }
            continue;
        }
        b[k++] = b[i];
        if (--c->conta == 0) { c->em_bloco = true; c->falta = -1; }
    }
    return k;
}

void para_utf8(const char *in, char *out, size_t max)
{
    bool ok = true;
    for (const unsigned char *p = (const unsigned char *)in; *p && ok; p++) {
        int k = *p < 0x80 ? 0 : (*p & 0xE0) == 0xC0 ? 1 : (*p & 0xF0) == 0xE0 ? 2 : (*p & 0xF8) == 0xF0 ? 3 : -1;
        if (k < 0) ok = false;
        while (ok && k-- > 0) if ((*++p & 0xC0) != 0x80) { ok = false; }
        if (!ok) break;
    }
    if (ok) { copiar(out, max, in); return; }
    size_t k = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p && k + 3 < max; p++) {
        if (*p < 0x80) out[k++] = (char)*p;
        else { out[k++] = (char)(0xC0 | *p >> 6); out[k++] = (char)(0x80 | (*p & 63)); }
    }
    out[k] = 0;
}

static size_t q_aac(const uint8_t *b)   // tamanho do quadro ADTS, ou 0
{
    if (b[0] != 0xFF || (b[1] & 0xF6) != 0xF0 || (b[2] >> 2 & 15) > 12) return 0;
    size_t t = (b[3] & 3) << 11 | b[4] << 3 | b[5] >> 5;
    return t > 7 ? t : 0;
}

static size_t q_mp3(const uint8_t *b)   // tamanho do quadro MPEG 1/2/2.5 camada 3, ou 0
{
    static const uint16_t k1[] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0};
    static const uint16_t k2[] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0};
    static const uint16_t hz[] = {44100, 48000, 32000, 0};
    if (b[0] != 0xFF || (b[1] & 0xE6) != 0xE2) return 0;
    int v = b[1] >> 3 & 3, k = (v == 3 ? k1 : k2)[b[2] >> 4], h = hz[b[2] >> 2 & 3];
    if (v == 1 || !k || !h) return 0;
    if (v != 3) h /= v == 2 ? 2 : 4;
    return (v == 3 ? 144000 : 72000) * k / h + (b[2] >> 1 & 1);
}

codec_t farejar(const uint8_t *b, size_t n)
{
    for (size_t i = 0; i + 8 < n; i++) {
        if (b[i] != 0xFF) continue;
        for (int f = 0; f < 2; f++) {
            size_t p = i, t = 1;
            int c = 0;
            while (c < 3 && p + 8 < n && (t = f ? q_mp3(b + p) : q_aac(b + p))) { p += t; c++; }
            if (c == 3) return f ? C_MP3 : C_AAC;
        }
    }
    return C_OUTRO;
}

// ------------------------------------------------------------ apagar da lista do app
bool json_sem(const char *in, int alvo, char *out)
{
    int prof = 0, n = -1;
    bool txt = false;
    const char *a = NULL, *f = NULL;      // início e fim do elemento
    const char *p = in;
    for (; *p && !f; p++) {
        if (txt) { if (*p == '\\' && p[1]) p++; else if (*p == '"') txt = false; continue; }
        if (*p == '"') txt = true;
        else if (*p == '[' || *p == '{') { if (prof == 1 && ++n == alvo) a = p; prof++; }
        else if (*p == ']' || *p == '}') { prof--; if (prof == 1 && n == alvo) f = p + 1; else if (!prof) break; }
    }
    if (!a || !f) return false;
    const char *d = f;
    while (*d && strchr(" \r\n\t", *d)) d++;
    if (*d == ',') f = d + 1;             // leva a vírgula de trás; se for o último, a da frente
    else {
        const char *e = a;
        while (e > in && strchr(" \r\n\t", e[-1])) e--;
        if (e > in && e[-1] == ',') a = e - 1;
    }
    memmove(out, in, a - in);
    memmove(out + (a - in), f, strlen(f) + 1);
    return true;
}

bool id_meu(const char *id, uint32_t placa)
{
    char m[16];
    if (strncmp(id, "tel", 3)) return false;
    if (id[3] != '-') return strlen(id) == 19 && strspn(id + 3, "0123456789abcdef") == 16;
    snprintf(m, sizeof m, "tel-%08lx-", (unsigned long)placa);
    return !strncmp(id, m, 13);
}
