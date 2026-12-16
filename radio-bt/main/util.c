#include "util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

bool url_ler(const char *u, url_t *o)
{
    memset(o, 0, sizeof *o);
    if (strncasecmp(u, "http://", 7)) return false;
    u += 7;
    size_t n = strcspn(u, ":/?");
    if (!n || n >= sizeof o->host) return false;
    memcpy(o->host, u, n);
    u += n;
    strcpy(o->porta, "80");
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
        char v[200];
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
