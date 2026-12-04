#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "cJSON.h"
#include "orbit.h"

#define ORBIT_MAX_BYTES 1024
#define ORBIT_MAX_CONTAGEM 9999
#define ORBIT_MAX_ESPERA_MIN 129600
#define ORBIT_MAX_TAREFAS_BYTES 6144
#define ORBIT_MAX_AGENDA_BYTES 4096
#define ORBIT_MAX_MENSAGEM_BYTES 1536
#define ORBIT_MAX_FILA_MSG_BYTES 4096
#define ORBIT_MAX_REVISAO_BYTES 9600
#define ORBIT_PORTA_PADRAO 8090  // porta do serviço da placa no PC (OrbitCompanion)
#define ORBIT_CACHE_KEY "cache-orbit"
#define ORBIT_CACHE_TAREFAS_KEY "cache-orbit-tarefas"

void orbit_garantir_lock(void);
void orbit_lock(void);
void orbit_unlock(void);
void *orbit_aloc(size_t n);
void orbit_copiar_utf8(char *dst, size_t n, const char *src);
void orbit_bump_versao(void);

// Com orbit_lock().
const char *orbit_url_da_rede_locked(void);
void orbit_acesso(char *base, size_t nb, char *chave, size_t nc);

// Helpers de leitura estrita JSON (orbit_json.c).
bool orbit_json_dentro(const cJSON *obj, const char *const *permitidos);
bool orbit_json_contagem(const cJSON *grupo, const char *campo, int *saida);
bool orbit_json_contagem_ate(const cJSON *grupo, const char *campo, int *saida, int max);
void orbit_json_copiar_hora(char *dst, const cJSON *v);
bool orbit_json_hora_valida_ou_nula(const cJSON *v, char dst[6]);
bool orbit_json_dia_valido(const cJSON *v, char dst[11]);
bool orbit_json_texto_obrigatorio(const cJSON *obj, const char *campo, size_t max_bytes, char *dst, size_t n);
bool orbit_mensagens_fila_ler(const char *json, orbit_mensagem_t *out, int max, int *out_n, int *out_sem_resposta, time_t *out_gerado);
