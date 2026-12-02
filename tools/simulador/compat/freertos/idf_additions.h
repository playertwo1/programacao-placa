#pragma once
#include "task.h"
#define xTaskCreateWithCaps(fn, name, stack, arg, prio, h, caps) xTaskCreate(fn, name, stack, arg, prio, h)
#define vTaskDeleteWithCaps(h) vTaskDelete(h)
