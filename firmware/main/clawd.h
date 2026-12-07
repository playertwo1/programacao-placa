#pragma once

// Clawd na tela inicial do produto Programação: o caranguejo do clawd-on-desk reage aos agentes que o hub
// recebe do Lumen (trabalhando, pedido pendente, terminou) e ao toque. Os quadros vêm de clawd_quadros.c,
// gerado por tools/clawd_placa.

#include "lvgl.h"

void clawd_iniciar(void);              // reserva os buffers na PSRAM (antes da UI)
void clawd_ui_embutir(lv_obj_t *pai);  // tarefa do LVGL: cria a imagem e o timer da animação
