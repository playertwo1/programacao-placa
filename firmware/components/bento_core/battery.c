// Leitura mínima do PMU AXP2101, direto nos registradores.
// Registradores conferidos com a XPowersLib usada no exemplo 01_AXP2101 da Waveshare.
#include "battery.h"
#include "esp_check.h"

#define AXP2101_ADDR      0x34
#define REG_STATUS1       0x00  // bit5 VBUS ok, bit3 bateria presente
#define REG_STATUS2       0x01  // bits[7:5]: 001 carregando, 010 descarregando
#define REG_GAUGE_CTRL    0x18  // bit3 liga o medidor de carga
#define REG_ADC_CTRL      0x30  // bit0 tensão da bateria, bit1 pino TS
#define REG_VBAT_H        0x34
#define REG_VBAT_L        0x35
#define REG_BAT_PERCENT   0xA4
#define TIMEOUT_MS        100

static const char *TAG = "battery";
static i2c_master_dev_handle_t s_pmu;

static esp_err_t rd(uint8_t reg, uint8_t *val)
{
    return i2c_master_transmit_receive(s_pmu, &reg, 1, val, 1, TIMEOUT_MS);
}

static esp_err_t update_bits(uint8_t reg, uint8_t set, uint8_t clr)
{
    uint8_t v;
    ESP_RETURN_ON_ERROR(rd(reg, &v), TAG, "read 0x%02x", reg);
    uint8_t buf[2] = {reg, (uint8_t)((v | set) & ~clr)};
    return i2c_master_transmit(s_pmu, buf, sizeof(buf), TIMEOUT_MS);
}

esp_err_t battery_init(i2c_master_bus_handle_t bus)
{
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = AXP2101_ADDR,
        .scl_speed_hz = 400000,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &cfg, &s_pmu), TAG, "add device");
    // Liga a medição da bateria e desliga o pino TS: a placa não tem sensor de
    // temperatura na bateria, e com o TS ligado o carregamento falha.
    ESP_RETURN_ON_ERROR(update_bits(REG_ADC_CTRL, 1 << 0, 1 << 1), TAG, "adc");
    ESP_RETURN_ON_ERROR(update_bits(REG_GAUGE_CTRL, 1 << 3, 0), TAG, "gauge");
    return ESP_OK;
}

esp_err_t battery_read(battery_status_t *out)
{
    uint8_t s1, s2, h, l, pct;
    ESP_RETURN_ON_ERROR(rd(REG_STATUS1, &s1), TAG, "status1");
    ESP_RETURN_ON_ERROR(rd(REG_STATUS2, &s2), TAG, "status2");
    out->usb_present = (s1 & (1 << 5)) && !(s2 & (1 << 3));
    out->battery_present = s1 & (1 << 3);
    out->charging = (s2 >> 5) == 0x01;
    out->percent = -1;
    out->voltage_mv = 0;
    if (out->battery_present) {
        ESP_RETURN_ON_ERROR(rd(REG_BAT_PERCENT, &pct), TAG, "percent");
        ESP_RETURN_ON_ERROR(rd(REG_VBAT_H, &h), TAG, "vbat h");
        ESP_RETURN_ON_ERROR(rd(REG_VBAT_L, &l), TAG, "vbat l");
        out->percent = pct > 100 ? 100 : pct;
        out->voltage_mv = ((h & 0x1F) << 8) | l;
    }
    return ESP_OK;
}
