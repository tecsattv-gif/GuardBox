#pragma once
// Partes sem dependência do ESP-IDF (testadas no PC: teste_util.c)
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct { char host[128], porta[6], cam[400]; bool tls; } url_t;
bool url_ler(const char *u, url_t *o);               // http:// ou https://

typedef enum { C_OUTRO, C_MP3, C_AAC, C_TEXTO } codec_t;   // C_TEXTO: página ou lista .pls/.m3u
typedef struct { int codigo; codec_t codec; int metaint; char local[512]; } resp_t;
void resp_ler(char *cab, resp_t *r);                 // cabeçalho HTTP ou "ICY 200 OK"

// conversão para 44100 Hz estéreo (interpolação linear, contínua entre blocos)
typedef struct { uint32_t passo, frac; int16_t l, r; int taxa; bool ini; } conv_t;
size_t conv(conv_t *c, int taxa, int canais, const int16_t *in, size_t frames,
            size_t *usados, int16_t *out, size_t max_frames);

void form_campo(const char *corpo, const char *nome, char *out, size_t max);
bool nome_de_radio(const char *nome);   // rádios que esperam que o telefone os procure (Pioneer)
size_t json_txt(const char *in, char *out, size_t max);

// Tira de um texto JSON [{..},{..}] o elemento i, sem mexer numa letra do resto. Devolve false se não o encontra.
bool json_sem(const char *in, int i, char *out);   // out: do tamanho de in

// Quem pôs a rádio: esta telinha marca as suas com "tel-XXXXXXXX-". Antes da 0.9.0 o id era "tel" + 16 letras,
// e só havia uma telinha: também contam como desta.
bool id_meu(const char *id, uint32_t placa);

// link de som dentro de uma lista .pls / .m3u (não serve para HLS .m3u8)
bool lista_link(const char *corpo, char *out, size_t max);
// endereço que a telinha consegue tocar (http ou https); HLS (.m3u8) não dá
bool url_tocavel(const char *in, char *out, size_t max);

// Lê, aos bocados, a resposta do Firestore com a lista do app WebRádio
// (documento listas/{código}, campo "dados" = JSON das rádios dentro de um texto)
// e chama cb para cada rádio com nome e endereço. Não guarda os logos.
typedef void (*radio_cb)(void *ctx, const char *nome, const char *url);
typedef struct { int st; char h[4]; int nh; uint32_t alto; } desc_t;   // \uXXXX, \" ...
typedef struct {
    int fase, casa;
    desc_t fora, dentro;
    int prof;
    bool em_txt, e_chave, espera_chave, cheio;
    char chave[12], val[400];
    size_t nv;
    char nome[48], url[400], id[48];   // id da rádio que vai ser entregue
    radio_cb cb;
    void *ctx;
} lparse_t;
void lparse_ini(lparse_t *p, radio_cb cb, void *ctx);
void lparse_dar(lparse_t *p, const char *d, size_t n);

// Nome da música (metadados ICY): tira os blocos de texto do meio do som.
typedef struct {
    int metaint, conta;     // bytes de som entre blocos; quantos faltam até ao próximo bloco
    int falta, nmeta;       // bytes do bloco ainda por ler; guardados
    bool em_bloco, novo;
    char meta[256], titulo[96];
} icy_t;
void icy_ini(icy_t *c, int metaint);
size_t icy_filtrar(icy_t *c, uint8_t *b, size_t n);   // devolve quantos bytes de som ficaram em b

// Nomes de músicas que vêm em Latin-1 passam a UTF-8 (os que já são UTF-8 ficam iguais)
void para_utf8(const char *in, char *out, size_t max);

// Vê nos próprios dados se é MP3 ou AAC (3 quadros seguidos que batem certo): há rádios que dizem um e mandam outro
codec_t farejar(const uint8_t *b, size_t n);
