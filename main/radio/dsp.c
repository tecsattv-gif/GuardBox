#include "dsp.h"
#include <math.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define EXT_RAM_BSS_ATTR
#endif

#define FFT 512
typedef struct { float b0, b1, b2, a1, a2; } coef_t;
static coef_t s_c[EQ_N];
static volatile int s_db[EQ_N];
static int s_feito[EQ_N];
static float s_z[2][EQ_N][2], s_ganho = 1;
static float s_am[FFT];
static volatile unsigned s_p;

void dsp_eq(int b, int db) { if (b >= 0 && b < EQ_N) s_db[b] = db < -10 ? -10 : db > 10 ? 10 : db; }

static void calcular(int i, int db)   // extremos em prateleira, meio em sino (fórmulas RBJ)
{
    static const float f[EQ_N] = {100, 300, 1000, 3000, 10000};
    float A = powf(10, db / 40.0f), w = 2 * (float)M_PI * f[i] / 44100, c = cosf(w), s = sinf(w), a0;
    coef_t k;
    if (i == 0 || i == EQ_N - 1) {
        float al = s / 2 * sqrtf(2), r = 2 * sqrtf(A) * al, g = i ? -1 : 1;
        a0 = (A + 1) + g * (A - 1) * c + r;
        k.b0 = A * ((A + 1) - g * (A - 1) * c + r);
        k.b1 = g * 2 * A * ((A - 1) - g * (A + 1) * c);
        k.b2 = A * ((A + 1) - g * (A - 1) * c - r);
        k.a1 = -g * 2 * ((A - 1) + g * (A + 1) * c);
        k.a2 = (A + 1) + g * (A - 1) * c - r;
    } else {
        float al = s / (2 * 0.9f);
        a0 = 1 + al / A;
        k.b0 = 1 + al * A; k.b1 = -2 * c; k.b2 = 1 - al * A; k.a1 = -2 * c; k.a2 = 1 - al / A;
    }
    k.b0 /= a0; k.b1 /= a0; k.b2 /= a0; k.a1 /= a0; k.a2 /= a0;
    s_c[i] = k;
}

void dsp_som(const int16_t *lr, float *e, float *d, size_t fr)
{
    float *c[2] = {e, d};
    for (size_t i = 0; i < fr; i++) { e[i] = lr[i * 2]; d[i] = lr[i * 2 + 1]; }
    for (int b = 0; b < EQ_N; b++) {
        int db = s_db[b];
        if (db != s_feito[b]) { calcular(b, db); s_feito[b] = db; }
        if (!db) { memset(s_z[0][b], 0, sizeof s_z[0][b]); memset(s_z[1][b], 0, sizeof s_z[1][b]); continue; }
        coef_t k = s_c[b];
        for (int q = 0; q < 2; q++) {
            float z1 = s_z[q][b][0], z2 = s_z[q][b][1], *m = c[q];
            for (size_t i = 0; i < fr; i++) {
                float x = m[i], y = k.b0 * x + z1;
                z1 = k.b1 * x - k.a1 * y + z2;
                z2 = k.b2 * x - k.a2 * y;
                m[i] = y;
            }
            s_z[q][b][0] = z1; s_z[q][b][1] = z2;
        }
    }
    // limitador: reforçar uma banda não distorce, baixa o conjunto por instantes
    float g = s_ganho;
    unsigned p = s_p;
    for (size_t i = 0; i < fr; i++) {
        float a = fabsf(e[i]), a2 = fabsf(d[i]);
        if (a2 > a) a = a2;
        if (a * g > 32000) g = 32000 / a;
        else if (g < 1) g += (1 - g) * 0.00005f;
        e[i] *= g;
        d[i] *= g;
        s_am[p++ % FFT] = (e[i] + d[i]) * 0.5f;
    }
    s_ganho = g;
    s_p = p;
}

// Alto-falante pequeno mais alto: tira os graves que ele não dá (gastavam a folga), sobe tudo e segura os picos.
void dsp_forte(float *x, size_t n, float sobe)
{
    static float z1, z2, g = 1;
    // passa-altos de 2.ª ordem, 150 Hz (Butterworth, RBJ)
    static float b0, a1, a2;
    if (!b0) {
        float w = 2 * (float)M_PI * 150 / 44100, c = cosf(w), al = sinf(w) / sqrtf(2), a0 = 1 + al;
        b0 = (1 + c) / 2 / a0; a1 = -2 * c / a0; a2 = (1 - al) / a0;
    }
    for (size_t i = 0; i < n; i++) {
        float v = x[i], y = b0 * v + z1;
        z1 = -2 * b0 * v - a1 * y + z2;
        z2 = b0 * v - a2 * y;
        y *= sobe;
        float a = fabsf(y);
        if (a * g > 32000) g = 32000 / a;
        else if (g < 1) g += (1 - g) * 0.00015f;   // volta em cerca de 0,15 s
        x[i] = y * g;
    }
}

void dsp_barras(uint8_t o[BARRAS])
{
    static EXT_RAM_BSS_ATTR float re[FFT], im[FFT], jan[FFT], cs[FFT / 2], sn[FFT / 2];
    static uint8_t ini, ate[BARRAS + 1];
    if (!ini) {
        for (int i = 0; i < FFT; i++) jan[i] = 0.5f - 0.5f * cosf(2 * (float)M_PI * i / FFT);
        for (int i = 0; i < FFT / 2; i++) { cs[i] = cosf(2 * (float)M_PI * i / FFT); sn[i] = -sinf(2 * (float)M_PI * i / FFT); }
        ate[0] = 1;   // de 86 Hz a 15 kHz, espaçadas como o ouvido
        for (int b = 1; b <= BARRAS; b++) {
            int k = (int)(powf(175.0f, b / (float)BARRAS) + 0.5f);
            ate[b] = k <= ate[b - 1] ? ate[b - 1] + 1 : k;
        }
        ini = 1;
    }
    unsigned p = s_p;
    for (int i = 0; i < FFT; i++) {
        int r = 0;
        for (int b = 0; b < 9; b++) if (i >> b & 1) r |= 256 >> b;
        re[r] = s_am[(p + i) % FFT] * jan[i];
        im[i] = 0;
    }
    for (int n = 2; n <= FFT; n <<= 1)
        for (int i = 0; i < FFT; i += n)
            for (int j = 0; j < n / 2; j++) {
                float c = cs[j * (FFT / n)], s = sn[j * (FFT / n)];
                int a = i + j, b = a + n / 2;
                float x = re[b] * c - im[b] * s, y = re[b] * s + im[b] * c;
                re[b] = re[a] - x; im[b] = im[a] - y; re[a] += x; im[a] += y;
            }
    for (int b = 0; b < BARRAS; b++) {
        float e = 0;
        for (int k = ate[b]; k < ate[b + 1]; k++) { float q = re[k] * re[k] + im[k] * im[k]; if (q > e) e = q; }
        // 0 dB = tom no máximo; os agudos têm menos energia, por isso sobem um pouco
        float db = 10 * log10f(e / (8.4e6f * 8.4e6f) + 1e-12f) + b * 1.3f;
        int v = (int)((db + 58) * 100 / 50);
        o[b] = v < 0 ? 0 : v > 100 ? 100 : v;
    }
}
