#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "sdkconfig.h"

#define HIST_AG_TOPIC "pc/agentes/historico-24h"
#define HIST_AG_ENVELOPE_MAX (10 * 1024)

typedef struct {
    uint32_t fim;
    uint32_t duracao_s;
    char id[25];
    uint8_t provedor; // 0=claude, 1=codex, 2=antigravity
    uint8_t estado;   // 0=concluido, 1=cancelado/interrompido, 2=falhou/erro
    char projeto[48];
    char resumo[96];
    char motivo_falha[96];
} hist_registro_t;

void hist_ag_init(const char *key);
void hist_ag_trocar_chave(const char *key);
bool hist_ag_receber(const char *key, const char *envelope);
void hist_ag_presenca(bool online);
void hist_ag_abrir(void);
void hist_ag_abrir_pagina(void);
void hist_ag_fechar(void);
void hist_ag_tick(void);
bool hist_ag_registrar_habitat(uint8_t provedor, uint32_t fim_ts);

// Consulta as últimas sessões encerradas para a tela de Agentes
// Retorna quantidade preenchida (até max_itens, limitado a 10)
unsigned hist_ag_ultimas_encerradas(hist_registro_t *dst, unsigned max_itens);

// Abre tela de detalhe de um registro encerrado
void hist_ag_abrir_detalhe(const hist_registro_t *reg);

#ifdef CONFIG_APP_DEV_TOOLS
bool hist_ag_teste(void);
void hist_ag_previa(void);
#endif
