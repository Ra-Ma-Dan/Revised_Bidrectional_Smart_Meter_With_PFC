#include <stdio.h>
#include <math.h>
#include "esp_log.h"
#include "rom/ets_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "time.h"
#include "stdlib.h"

#include "ATM90E26.h"
#include "my_gpio.h"

static const char *TAG = "ATM90E26";

// ============================================================================
// ATM90E26 Register Map
// ============================================================================
#define REG_SOFTRESET   0x00
#define REG_SYSSTATUS   0x01
#define REG_FUNCEN      0x02
#define REG_SAGTH       0x03
#define REG_SMALLPMOD   0x04
#define REG_LASTDATA    0x06

// Metering Calibration Registers (0x20 - 0x2C)
#define REG_CALSTART    0x20
#define REG_PLCONSTH    0x21
#define REG_PLCONSTL    0x22
#define REG_LGAIN       0x23
#define REG_LPHI        0x24
#define REG_NGAIN       0x25
#define REG_NPHI        0x26
#define REG_PSTARTTH    0x27
#define REG_PNOLTH      0x28
#define REG_QSTARTTH    0x29
#define REG_QNOLTH      0x2A
#define REG_MMODE       0x2B
#define REG_CS1         0x2C

// Measurement Calibration Registers (0x30 - 0x3B)
#define REG_ADJSTART    0x30
#define REG_UGAIN       0x31
#define REG_IGAINL      0x32
#define REG_IGAINN      0x33
#define REG_UOFFSET     0x34
#define REG_IOFFSETL    0x35
#define REG_IOFFSETN    0x36
#define REG_POFFSETL    0x37
#define REG_QOFFSETL    0x38
#define REG_POFFSETN    0x39
#define REG_QOFFSETN    0x3A
#define REG_CS2         0x3B

// Live Measurement Registers (0x40 - 0x4F)
#define REG_APENERGY    0x40
#define REG_ANENERGY    0x41
#define REG_ATENERGY    0x42
#define REG_RPENERGY    0x43
#define REG_RNENERGY    0x44
#define REG_RTENERGY    0x45
#define REG_ENSTATUS    0x46
#define REG_IRMS        0x48
#define REG_URMS        0x49
#define REG_PMEAN       0x4A
#define REG_QMEAN       0x4B
#define REG_FREQ        0x4C
#define REG_POWERF      0x4D
#define REG_PANGLE      0x4E
#define REG_SMEAN       0x4F

// ============================================================================
// Calibration Defaults (50Hz Grid, 3200 imp/kWh)
// ============================================================================
#define CAL_PL_CONST_H  0x0015
#define CAL_PL_CONST_L  0xD174
#define CAL_MMODE       0x9422
#define CAL_U_GAIN      0x6720
#define CAL_I_GAIN_L    0x7A13



static spi_device_handle_t atm_spi_handle = NULL;
static float accumulated_energy_wh = 0.0f;

// ============================================================================
// Low-Level 24-Bit SPI Transfer
// ============================================================================
static uint16_t atm90e26_spi_transfer(uint8_t rw, uint8_t address, uint16_t val) {
    uint8_t tx_buf[3];
    uint8_t rx_buf[3] = {0, 0, 0};

    tx_buf[0] = ((rw & 0x01) << 7) | (address & 0x7F);
    tx_buf[1] = (val >> 8) & 0xFF;
    tx_buf[2] = val & 0xFF;
    
    spi_transaction_t trans = {
        .length = 24,
        .tx_buffer = tx_buf,
        .rx_buffer = rx_buf,
    };
    
    esp_err_t ret = spi_device_polling_transmit(atm_spi_handle, &trans);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "SPI transfer failed: %s", esp_err_to_name(ret));
        return 0;
    }
    
    return ((uint16_t)rx_buf[1] << 8) | rx_buf[2];
}

static void atm90e26_write(uint8_t address, uint16_t val) {
    atm90e26_spi_transfer(0, address, val);
    ets_delay_us(10);
}

static uint16_t atm90e26_read(uint8_t address) {
    uint16_t val = atm90e26_spi_transfer(1, address, 0x0000);
    ets_delay_us(10);
    return val;
}

// ============================================================================
// Calibration Checksum Calculator
// ============================================================================
static uint16_t calc_checksum(const uint16_t *regs, size_t count) {
    uint8_t low_sum = 0;
    uint8_t high_xor = 0;
    
    for (size_t i = 0; i < count; i++) {
        uint8_t hi = (regs[i] >> 8) & 0xFF;
        uint8_t lo = regs[i] & 0xFF;
        high_xor ^= hi ^ lo;
        low_sum  += hi + lo;
    }
    return ((uint16_t)high_xor << 8) | low_sum;
}

// ============================================================================
// Public API
// ============================================================================
esp_err_t atm90e26_init(void) {
    spi_bus_config_t buscfg = {
        .mosi_io_num = ATM_MOSI_PIN,
        .miso_io_num = ATM_MISO_PIN,
        .sclk_io_num = ATM_CLCK_PIN,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 32,
    };
    
    esp_err_t err = spi_bus_initialize(ATM_SPI_HOST, &buscfg, SPI_DMA_DISABLED);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "SPI bus init failed: %s", esp_err_to_name(err));
        return err;
    }
    
    spi_device_interface_config_t devcfg = {
        .clock_speed_hz = ATM_CLK_SPEED, // 200 kHz
        .mode = 3,                    // SPI Mode 3 (CPOL=1, CPHA=1)
        .spics_io_num = ATM_CS_PIN,
        .queue_size = 1,
    };
    
    err = spi_bus_add_device(ATM_SPI_HOST, &devcfg, &atm_spi_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SPI add device failed: %s", esp_err_to_name(err));
        return err;
    }

    // 1. Soft Reset
    atm90e26_write(REG_SOFTRESET, 0x789A);
    vTaskDelay(pdMS_TO_TICKS(50));
    
    // 2. Enable Metering & Sag Threshold
    atm90e26_write(REG_FUNCEN, 0x0030);
    atm90e26_write(REG_SAGTH, 0x1F2F);
    
    // 3. Metering Calibration (0x21 - 0x2B)
    atm90e26_write(REG_CALSTART, 0x5678);
    uint16_t cal_regs[11] = {
        CAL_PL_CONST_H, // 0x21
        CAL_PL_CONST_L, // 0x22
        0x0000,         // 0x23
        0x0000,         // 0x24
        0x0000,         // 0x25
        0x0000,         // 0x26
        0x08BD,         // 0x27
        0x0000,         // 0x28
        0x0AEC,         // 0x29
        0x0000,         // 0x2A
        CAL_MMODE       // 0x2B
    };
    
    for (uint8_t i = 0; i < 11; i++) {
        atm90e26_write(REG_PLCONSTH + i, cal_regs[i]);
    }
    uint16_t cs1 = calc_checksum(cal_regs, 11);
    atm90e26_write(REG_CS1, cs1);
    atm90e26_write(REG_CALSTART, 0x8765);
    
    // 4. Measurement Calibration (0x31 - 0x3A)
    atm90e26_write(REG_ADJSTART, 0x5678);
    uint16_t adj_regs[10] = {
        CAL_U_GAIN,     // 0x31
        CAL_I_GAIN_L,   // 0x32
        0x7530,         // 0x33
        0x0000,         // 0x34
        0x0000,         // 0x35
        0x0000,         // 0x36
        0x0000,         // 0x37
        0x0000,         // 0x38
        0x0000,         // 0x39
        0x0000          // 0x3A
    };
    
    for (uint8_t i = 0; i < 10; i++) {
        atm90e26_write(REG_UGAIN + i, adj_regs[i]);
    }
    uint16_t cs2 = calc_checksum(adj_regs, 10);
    atm90e26_write(REG_CS2, cs2);
    atm90e26_write(REG_ADJSTART, 0x8765);
    
    // 5. Check System Status
    uint16_t status = atm90e26_read(REG_SYSSTATUS);
    ESP_LOGI(TAG, "Initialized | SysStatus: 0x%04X | CS1: 0x%04X | CS2: 0x%04X", status, cs1, cs2);
    
    if (status & 0xC000) {
        ESP_LOGE(TAG, "Checksum mismatch in ATM90E26! Verify SPI wiring and USEL=GND.");
        return ESP_FAIL;
    }
    
    srand((unsigned int)time(NULL));
    
    return ESP_OK;
}

esp_err_t atm90e26_read_data(atm90e26_data_t *data) {
    if (data == NULL || atm_spi_handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    uint16_t status = atm90e26_read(REG_SYSSTATUS);
    if (status == 0xFFFF || status == 0x0000) {
        ESP_LOGW(TAG, "Invalid SPI response (0x%04X)", status);
        return ESP_ERR_TIMEOUT;
    }

    data->voltage        = atm90e26_read(REG_URMS) * 0.01f;
    data->current        = atm90e26_read(REG_IRMS) * 0.001f;
    data->power          = (float)((int16_t)atm90e26_read(REG_PMEAN));
    data->reactive_power = (float)((int16_t)atm90e26_read(REG_QMEAN));
    data->apparent_power = (float)((int16_t)atm90e26_read(REG_SMEAN));
    data->frequency      = atm90e26_read(REG_FREQ) * 0.01f;
    data->power_factor   = fabsf((float)((int16_t)atm90e26_read(REG_POWERF)) * 0.001f);

    // APenergy clears on read (0.1 Wh per LSB at 3200 imp/kWh)
    uint16_t delta_energy = atm90e26_read(REG_APENERGY);
    accumulated_energy_wh += (delta_energy * 0.1f);
    data->energy = accumulated_energy_wh;
    data->status = status;

    return ESP_OK;
}

esp_err_t atm90e26_reset_energy(void) {
    if (atm_spi_handle == NULL) return ESP_ERR_INVALID_STATE;

    (void)atm90e26_read(REG_APENERGY);
    accumulated_energy_wh = 0.0f;
    return ESP_OK;
}


float gen_random_float(float min, float max){
    double scale = ((double)rand() / (double)RAND_MAX);
    float num = (float)((scale + min) * (max - min));
    
    return num;
}

// float random_num(int min, int max){
//     float num = (rand() % max - min) + min;
    
//     return num;
// }

esp_err_t atm90e26_random_data(atm90e26_data_t *data){
    float current = gen_random_float(10, 40);
    float voltage = gen_random_float(220, 250);
    float pf = gen_random_float(0, 1);
    float active_power = current * voltage;
    float freq = gen_random_float(49, 50);
    float reactive_p = active_power * pf;
    float total_p = active_power + reactive_p;

    data->current = current;
    data->frequency = freq;
    data->voltage = voltage;
    data->power_factor = pf;
    data->apparent_power = total_p;
    data->reactive_power = reactive_p;
    data->power = active_power;

    return ESP_OK;
}