#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "esp_timer.h"

#ifdef __cplusplus
extern "C" {
#endif

// Local legado em NVS (string ou blob) de onde migrar na primeira leitura.
typedef struct {
    const char *ns;
    const char *key;
    bool is_blob;
    const char *key_alt;  // opcional: chave string mais antiga (ex.: "turns"); NULL se nao houver
} persist_legacy_t;

// Monta FAT (wear levelling) da particao "storage" em /data.
bool persist_init(void);

// JSON em PSRAM (NUL-terminado; liberar com free()) ou NULL.
// Ordem: /data/<name>.json -> NVS legado -> SD (sdcard_store).
char *persist_load(const char *name, size_t max_len, const persist_legacy_t *legacy);

// Grava /data/<name>.json de forma atomica (tmp + rename) e copia no SD como backup.
bool persist_save(const char *name, const char *json);

// Apaga a(s) chave(s) legada(s) do NVS (chamar apos persist_save bem-sucedido).
void persist_drop_legacy(const persist_legacy_t *legacy);

// Gravacao adiada: cada kick reinicia 80 ms e chama cb na tarefa de timers.
typedef struct {
    esp_timer_handle_t t;
} persist_debounce_t;

void persist_debounce_init(persist_debounce_t *d, const char *name, void (*cb)(void));
void persist_debounce_kick(persist_debounce_t *d);
void persist_debounce_cancelar(persist_debounce_t *d);

// F1.1: formato versionado dos arquivos de tarefas, alarmes e configurações (NVS "ui"), lidos pelos dois firmwares.
// Gravamos "v":PERSIST_FORMATO (e "cfg_v" no NVS). Se vier com versão MAIOR (gravado por um firmware mais novo),
// este firmware lê o que entende e NÃO grava por cima: o arquivo ou NVS fica como está.
#define PERSIST_FORMATO 1

void persist_ui_nvs_init(void);
bool persist_ui_pode_gravar(void);

// F4.2 / F4.3: estado de armazenamento para autoteste e fechamento limpo antes de reiniciar.
bool persist_esta_montada(void);
bool persist_gravacao_ativa(void);
void persist_pausar(bool pausar);
void persist_fechar_para_reinicio(void);

#ifdef __cplusplus
}
#endif
