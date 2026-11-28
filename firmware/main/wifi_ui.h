#pragma once
#include <stdbool.h>

// Abre a tela de Wi-Fi por cima da tela principal. Chamar de dentro do LVGL (evento ou timer).
void wifi_ui_open(void);

bool wifi_ui_is_open(void);

// Fecha a tela de Wi-Fi (e o portal, se aberto por ela). Tolera já estar fechada.
void wifi_ui_close(void);
