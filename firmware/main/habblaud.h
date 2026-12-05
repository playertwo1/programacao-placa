#pragma once

// Habblaud na placa (produto Programação): mostra a sala ativa do escritório do Habblaud. O PC desenha
// (tools/habblaud_ponte/ponte.mjs) e a placa só exibe o quadro 480x480 RGB565 que a ponte serve.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "lvgl.h"

typedef struct {
    bool configurado;      // há URL
    bool tem_chave;
    bool ao_vivo;          // recebeu quadro ou 304 há pouco
    int ultimo_http;       // último status (ou -1)
    time_t ultimo_ok_em;   // hora da última resposta boa (0 = nunca)
    uint32_t quadros;      // quadros novos exibidos desde o boot
} habblaud_saude_t;

void habblaud_iniciar(void);                                  // lê o NVS e inicia a coleta
void habblaud_definir_acesso(const char *url, const char *chave);
void habblaud_obter_url(char *saida, size_t n);
void habblaud_saude_obter(habblaud_saude_t *saida);

// Tarefa do LVGL (com a trava): cria a imagem de fundo no pai e, a cada tick, troca o quadro.
void habblaud_ui_embutir(lv_obj_t *pai);
void habblaud_ui_tick(void);
