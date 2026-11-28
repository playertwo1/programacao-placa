#pragma once
#include <stdbool.h>
#include "sdkconfig.h"

#define HIST_AG_TOPIC "pc/agentes/historico-24h"
#define HIST_AG_ENVELOPE_MAX (10 * 1024)
void hist_ag_init(const char *key);
void hist_ag_trocar_chave(const char *key);
bool hist_ag_receber(const char *key, const char *envelope);
void hist_ag_presenca(bool online);
void hist_ag_abrir(void);
void hist_ag_fechar(void);
void hist_ag_tick(void);

#ifdef CONFIG_APP_DEV_TOOLS
bool hist_ag_teste(void);
void hist_ag_previa(void);
#endif
