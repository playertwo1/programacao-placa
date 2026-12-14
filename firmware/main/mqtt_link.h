#pragma once

#include "sdkconfig.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool connected;
    bool has_broker;
    char host[64];      // so o host do broker, nunca senha nem chave
    uint32_t rx, tx;    // mensagens aplicadas / publicadas
    char last_error[48];
} mqtt_link_status_t;

// Cria a tarefa do MQTT (espera o Wi-Fi sozinha). Sem broker configurado fica desligado.
void mqtt_link_start(void);
bool mqtt_link_connected(void);
bool mqtt_link_has_broker(void);
void mqtt_link_status(mqtt_link_status_t *out);

// Publica sm/<sala>/<subtopico> cifrado (from "placa"). false se desconectado ou erro.
bool mqtt_link_publish_sealed(const char *subtopic, const char *plain_json, bool retain);

// JSON do QR de pareamento ({"t":"sm-mqtt",...}).
bool mqtt_link_get_pair_json(char *buf, size_t len);
void mqtt_link_room(char *buf, size_t len);
// Chave nova da sala: invalida os outros aparelhos e republica todas as tarefas e agenda.
void mqtt_link_revoke(void);
// Grava na NVS e reinicia o cliente. NULL mantem o valor; senha vazia tambem mantem.
void mqtt_link_set_broker(const char *uri, const char *user, const char *pass);
// URI e usuario atuais (para o portal; a senha nunca sai).
void mqtt_link_get_broker(char *uri, size_t ulen, char *user, size_t nlen);
bool mqtt_link_has_pass(void);
// Texto curto do estado para a tela de pareamento.
const char *mqtt_link_state_text(void);
// Chave da sala em uso (autoteste do harness e voz).
void mqtt_link_key(char *buf, size_t len);

// Enfileira ou despacha publicação direta de envelope de revisão/conflito
bool mqtt_link_publish_conflict(const char *entity_type, const char *entity_id, const char *conflict_json);

#ifdef CONFIG_APP_DEV_TOOLS
unsigned mqtt_link_testar_hmac_pedido(void);
#endif

#ifdef __cplusplus
}
#endif

#ifdef CONFIG_APP_DEV_TOOLS
unsigned mqtt_link_testar_pc(void);
#endif
