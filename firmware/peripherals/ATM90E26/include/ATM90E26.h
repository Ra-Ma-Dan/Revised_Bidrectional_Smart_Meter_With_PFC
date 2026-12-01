#ifndef ATM90E26_H
#define ATM90E26_H

#include <stdint.h>
#include "esp_err.h"
#include "driver\spi_master.h"

#define ATM_SPI_HOST    SPI2_HOST
#define ATM_CLK_SPEED   200000
static spi_device_handle_t atm_spi = NULL;
static float accumulated_energy_wh = 0.0f;


typedef struct {
    float voltage;       // Volts (V)
    float current;       // Amperes (A)
    float power;         // Active Power (W)
    float reactive_power;// Reactive Power (VAR)
    float apparent_power;// Apparent Power (VA)
    float energy;        // Accumulated Active Energy (Wh)
    float frequency;     // Grid Frequency (Hz)
    float power_factor;  // Power Factor (0.00 - 1.00)
    uint16_t status;     // System Status / Fault Flags
} atm90e26_data_t;

esp_err_t atm90e26_init(void);
esp_err_t atm90e26_read_data(atm90e26_data_t *data);
esp_err_t atm90e26_reset_energy(void);

esp_err_t atm90e26_random_data(atm90e26_data_t *data);

#endif // ATM90E26_H