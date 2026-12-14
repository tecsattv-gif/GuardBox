#pragma once
// GuardBox ponte - partilhado entre o Bluetooth (ponte.c) e o Wi-Fi (rede.c)
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PONTE_VERSAO  "0.4.0"

// Manda uma linha de texto à placa grande (o \n é acrescentado).
void placa_linha(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
// Manda bytes já formatados (sem \n) seguidos de \n.
void placa_escrever(const char *txt, size_t n);

// Wi-Fi, internet para a placa grande e atualização da própria ponte.
void rede_iniciar(void);
bool rede_comando(char *linha);   // true se a linha era do Wi-Fi/internet
void rede_estado_periodico(void); // chamado de 2 em 2 s

// IP do telefone do hotspot (gateway); false se o Wi-Fi não está ligado
bool rede_gateway(char *out, size_t n);
