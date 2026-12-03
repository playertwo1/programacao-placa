#pragma once
// F4: troca segura entre os firmwares Trabalho (app0), Programação (app1) e Pokémon (app2), autoteste e retorno.
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    TROCA_ALVO_PADRAO = -1,
    TROCA_ALVO_TRABALHO = 0,
    TROCA_ALVO_PROGRAMACAO = 1,
    TROCA_ALVO_POKEMON = 2,
} troca_alvo_t;

typedef enum {
    TROCA_OK = 0,
    TROCA_SEM_SUPORTE,
    TROCA_MESMO_SLOT,
    TROCA_SLOT_AUSENTE,
    TROCA_IMAGEM_INVALIDA,
    TROCA_PRODUTO_INESPERADO,
    TROCA_ALARME_TOCANDO,
    TROCA_ALARME_EM_BREVE,
    TROCA_GRAVACAO_ATIVA,
    TROCA_FALHA_OTA,
} troca_estado_t;

typedef struct {
    bool disponivel;
    troca_estado_t estado;
    char em_uso[24];
    char versao_uso[32];
    char alvo_nome[24];
    char alvo_versao[32];
    char motivo[80];
} troca_info_t;

// Inspeciona o slot OTA de destino, produto esperado, alarmes e gravações (F4.2).
void troca_consultar_alvo(troca_alvo_t alvo, troca_info_t *out);
void troca_consultar(troca_info_t *out);

// Revalida todas as regras, salva estado, fecha arquivos, ajusta o slot e reinicia (F4.2 / F4.3).
// Em falha antes do reinício, devolve o código e preenche `motivo`.
troca_estado_t troca_executar_alvo(troca_alvo_t alvo, char *motivo, size_t n);
troca_estado_t troca_executar(char *motivo, size_t n);

// Autoteste de boot (F4.3 / F4.4): confirma o slot novo (se estiver PENDING_VERIFY) somente depois
// que tela, armazenamento e agendador de alarmes passam. Wi-Fi, Lumen, Orbit e microSD ausentes não reprovam.
bool troca_autoteste_boot(bool tela_ok, bool *rollback_pendente);

#ifdef __cplusplus
}
#endif
