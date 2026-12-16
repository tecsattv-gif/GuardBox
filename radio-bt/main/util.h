#pragma once
// Partes sem dependência do ESP-IDF (testadas no PC: teste_util.c)
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct { char host[100], porta[6], cam[160]; } url_t;
bool url_ler(const char *u, url_t *o);               // só http://

typedef enum { C_OUTRO, C_MP3, C_AAC, C_TEXTO } codec_t;
typedef struct { int codigo; codec_t codec; char local[200]; } resp_t;
void resp_ler(char *cab, resp_t *r);                 // cabeçalho HTTP ou "ICY 200 OK"

// conversão para 44100 Hz estéreo (interpolação linear, contínua entre blocos)
typedef struct { uint32_t passo, frac; int16_t l, r; int taxa; bool ini; } conv_t;
size_t conv(conv_t *c, int taxa, int canais, const int16_t *in, size_t frames,
            size_t *usados, int16_t *out, size_t max_frames);

void form_campo(const char *corpo, const char *nome, char *out, size_t max);
bool nome_de_radio(const char *nome);   // rádios que esperam que o telefone os procure (Pioneer)
size_t json_txt(const char *in, char *out, size_t max);
