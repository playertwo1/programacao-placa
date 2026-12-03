#pragma once
#include <stdbool.h>

void descanso_eco_init(void);
void descanso_eco_tick(bool elegivel, bool entrada_pressionada, bool tem_pmu);
bool descanso_eco_ativo(void);
bool descanso_eco_acordar(void);
void descanso_eco_registrar_ao_acordar(void (*cb)(void));
void descanso_eco_ajustes_abrir(void);
void descanso_eco_ajustes_fechar(void);
