#pragma once
// GuardBox - rádio pela internet (o motor é o do projeto RadioNet: github.com/tecsattv-gif/radionet).
// Corre à parte: se falhar, só a rádio para. Os avisos dos radares e do tacógrafo não passam por aqui para tocar no alto-falante.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "nvs.h"

// As definições da rádio têm uma NVS só delas (fim da partição "storage", ver cola.c): a do GuardBox é pequena para a lista.
#define VERSAO "0.11.2"   // do motor da rádio (RadioNet); a do programa está em main.c
#define NVS_RADIO "radio"
#define nvs_open(espaco, modo, h) nvs_open_from_partition(NVS_RADIO, espaco, modo, h)

#define URL_PADRAO "http://centova5.transmissaodigital.com:8110/"   // Studio Souto Sertanejo Raiz

int  num_ler(const char *chave, int padrao);
void num_gravar(const char *chave, int v);
extern volatile bool g_wifi;      // o Wi-Fi da própria placa está ligado

// lista.c: lista de rádios do app WebRádio (Firebase)
#define LISTA_MAX  100
#define LISTA_NOME 48
#define LISTA_URL  400
#define FB_CHAVE "AIzaSyB-vNW98HcJa-5RBlqWWmTkKo-tc6AW2dA"
#ifndef FB_LISTAS
#define FB_LISTAS "https://firestore.googleapis.com/v1/projects/webradio001-c911b/databases/(default)/documents/listas/"
#endif
void lista_iniciar(void);
void lista_passar(int (*ja)(const char *url));   // as guardadas que já estão na nuvem passam para as do app
int  lista_baixar(void);                 // número de rádios guardadas, ou -1 se não deu
int  lista_total(void);                  // do app + guardadas na telinha
int  lista_do_app(void);
#define MINHAS_MAX 30
int  lista_juntar(const char *nome, const char *url);   // devolve a posição, ou -1 se está cheia
bool lista_tirar(int i);                 // só se lista_minha(i); as que já estão no app saem de lá a seguir (nuvem.c)
bool lista_minha(int i);                 // pode apagar-se aqui: foi posta por esta telinha, ou o utilizador é o dono da lista
bool lista_so_aqui(int i);               // ainda não foi para o app
uint32_t placa_id(void);
// rádios tiradas aqui e ainda por apagar na lista do app
int  apagar_total(void);
bool apagar_tem(const char *url);
int  apagar_copia(uint32_t v[LISTA_MAX]);      // resumos dos endereços
void apagar_feitas(const uint32_t *v, int n);
uint32_t lista_resumo(const char *url);
void lista_dono_por(bool sim);           // o dono da lista (quem criou o código) apaga qualquer uma
bool lista_dono(void);
bool lista_ler(int i, char *nome, size_t nmax, char *url, size_t umax);
// favoritas: guardadas pelo endereço, para não se perderem quando a lista muda de ordem
#define FAV_MAX (LISTA_MAX + MINHAS_MAX)
bool fav_url(const char *url);
bool fav_e(int i);                       // a rádio i da lista é favorita
int  fav_trocar(int i);                  // 1 = ficou favorita, 0 = deixou de ser, -1 = não deu
unsigned fav_versao(void);               // muda a cada troca
bool fav_so(void);                       // só favoritas: a lista e os botões anterior/próxima
void fav_so_por(bool sim);
int  fav_seguinte(int i, int sentido, int n);   // próxima rádio da lista de n (só favoritas, se for o caso)
void lista_codigo(char *out, size_t max);
bool lista_guardar_codigo(const char *c); // "" apaga
typedef enum { LS_NADA, LS_BAIXA, LS_OK, LS_NAO_HA, LS_FALHOU } lsit_t;   // como correu a última descarga
lsit_t lista_situacao(void);

// radio.c
typedef enum { R_SEM_WIFI, R_LISTA, R_LIGAR, R_CARREGAR, R_TOCAR, R_ERRO, R_PARADA, R_FORMATO } rest_t;
typedef struct {
    rest_t est;
    int idx, n;                    // posição na lista (0 = primeira); n = 0 sem lista
    char nome[LISTA_NOME], musica[128];
    char formato[8];               // "MP3", "AAC"
    int hz, canais, kbps, reserva; // reserva em %
    uint32_t cortes, quedas;
    bool avulsa, minha;            // achada na busca e ainda por guardar; pode ser apagada aqui
    unsigned versao_lista;         // muda quando chega uma lista nova
} radio_t;
void radio_iniciar(void);
void radio_estado(radio_t *o);
void radio_mudar(int passo);       // +1 próxima, -1 anterior
void radio_ir(int i);              // rádio i da lista (0 = primeira)
void radio_avulsa(const char *nome, const char *url);   // toca uma rádio que não está na lista
bool radio_guardar(void);          // põe a avulsa na lista
void radio_tirar(void);            // tira da lista a guardada que está a tocar
void radio_lista_mudou(void);      // as posições mudaram, a rádio que toca é a mesma
void radio_tocar(bool sim);
bool radio_a_tocar(void);
void radio_atualizar_lista(void);
void radio_volume(int v);          // 0 a 100
int  radio_volume_atual(void);
void radio_volume_guardar(void);

// ligacao.c: fios até à plaquinha do Bluetooth
void lig_iniciar(void);
bool lig_ha(void);                 // a plaquinha responde
bool lig_bluetooth(void);          // e está ligada ao Pioneer
bool lig_pronta(void);             // pode receber som (mesmo que a música esteja no alto-falante)
bool lig_ativa(void);              // e a música vai para lá
bool lig_bloco(const int16_t *pcm);
const char *lig_nome(void);
int  lig_gnd(void);                // 17 ou 18: esse fio está encostado ao GND
void lig_saida(int i);            // 0 Pioneer se houver, 1 só alto-falante, 2 só Pioneer
bool lig_espera(void);            // só Pioneer, e ele não está: a telinha fica calada
#define NA_SAIDA_BT (lig_ativa() || lig_espera())   // de quem é o volume que se vê
const char *lig_versao(void);      // "" = programa antigo, sem atualização pelos fios
// manda um programa novo à plaquinha; "parar" é consultado pelo caminho
bool lig_atualizar(const uint8_t *d, uint32_t n, volatile int *pct);
void lig_reiniciar(void);
void lig_diz(char *o, size_t n);
// aparelhos Bluetooth, procurados pela plaquinha (a partir da 0.5.0)
typedef struct { char nome[40]; int8_t sinal; uint8_t flags, bda[6]; } aparelho_t;   // flags: BTA_* (fio.h)
bool bts_sabe(void);
void bts_procurar(void);
int  bts_estado(unsigned *v, int *sit);          // quantos; sit: bts_t (fio.h)
bool bts_ler(int i, aparelho_t *a);
void bts_ligar(const aparelho_t *a);

// busca.c: procura rádios na internet (radio-browser.info)
#define BUSCA_MAX 40
typedef struct { char nome[LISTA_NOME], url[LISTA_URL], info[28]; } achada_t;
typedef enum { B_NADA, B_PROCURA, B_FEITA, B_FALHOU } bsit_t;
void busca_iniciar(void);
void busca_pedir(const char *txt, const char *pais);   // pais: "BR", "PT"... ou ""
bsit_t busca_estado(int *n, unsigned *versao);
bool busca_ler(int i, achada_t *a);
bool busca_pendente(void);
void busca_fazer(void);            // na tarefa de atualizar.c

// nuvem.c: manda as rádios guardadas na telinha para a lista do app
void nuvem_pedir(int daqui_s);
bool chave_guardar(const char *c);       // chave do dono, dada pelo app; "" apaga
void dono_iniciar(void);
void dono_mudou(void);                   // código ou chave novos, com a rádio a andar
int  dono_estado(void);                  // 0 sem chave, 1 por confirmar, 2 é o dono, 3 chave errada
bool nuvem_na_hora(void);
void nuvem_fazer(void);            // na tarefa de atualizar.c
int  nuvem_enviadas(void);         // quantas foram desde a última pergunta
bool nuvem_diz(char *o, size_t n);

// controle.c: a telinha comandada pelo navegador do telefone, na mesma rede
void controle_iniciar(void);
void controle_passo(void);               // de 100 em 100 ms, na tarefa principal
bool controle_ligado(void);
void controle_ligar(bool sim);
bool controle_novo(void);                // nunca se ligou nem desligou
void controle_codigo(char o[7]);
void controle_novo_codigo(void);         // os telefones que entraram com o antigo deixam de poder
bool controle_ip(char *o, size_t n);

// cola.c
void radionet_iniciar(void);             // chamar com a NVS e o som prontos; não espera por nada
bool radionet_segura(void);              // desligada de vez depois de quatro reinícios por erro
void radionet_outra_vez(void);           // tenta outra vez no próximo arranque
bool radionet_ok(void);                  // false = sem memória para as definições: a rádio não arrancou
bool radionet_parou_sozinha(void);       // a placa reiniciou duas vezes com a rádio ligada: ficou parada
bool radionet_esp_bluetooth(void);       // a ESP32 dos fios leva o som ao Bluetooth (senão, é a ponte antiga)
void radionet_esp_por(bool bluetooth);   // vale depois de reiniciar
// mistura.c: som para o Bluetooth, com os avisos do GuardBox por cima
void mist_iniciar(void);
void mist_bloco(int16_t *pcm);           // um bloco de FIO_FR quadros estéreo
// ui_radio.c
void ui_eq(int banda, int v, bool guardar);   // de outra tarefa: mexe também nas barras da tela
void ui_eq_pronto(int n);
void ui_eq_ler(int8_t v[5]);
