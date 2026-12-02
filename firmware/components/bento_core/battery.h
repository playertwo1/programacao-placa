#pragma once
#include <stdbool.h>
#include "driver/i2c_master.h"
#include "esp_err.h"

typedef struct {
    bool battery_present;
    bool usb_present;
    bool charging;
    int percent;     // -1 sem bateria
    int voltage_mv;  // 0 sem bateria
} battery_status_t;

// Liga as medições do AXP2101 (endereço 0x34) no barramento I2C da placa.
esp_err_t battery_init(i2c_master_bus_handle_t bus);
esp_err_t battery_read(battery_status_t *out);
