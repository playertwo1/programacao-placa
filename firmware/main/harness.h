#pragma once

#include "lvgl.h"

// Inicia o harness de teste pela USB Serial/JTAG (comandos !ping, !snap, !tap, !swipe).
void harness_start(lv_display_t *disp);
