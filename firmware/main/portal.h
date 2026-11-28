#pragma once
#include <stdbool.h>

bool portal_start(bool with_softap);
void portal_stop(void);
bool portal_active(void);
// Credenciais da sessao atual (para mostrar na tela da placa; nunca logar): senha do Wi-Fi
// da placa (8 caracteres) e codigo de acesso do portal (6 digitos). Vazias com o portal parado.
const char *portal_ap_pass(void);
const char *portal_code(void);
