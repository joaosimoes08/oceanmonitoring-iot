#include <stdio.h>
#include <math.h>
#include <string.h>
#include "esp_sleep.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_rom_sys.h"
#include "driver/i2c.h"
#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "nvs_flash.h"
#include "esp_dsp.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host/util/util.h"  // Header for ble_hs_util functions
#include "services/gap/ble_svc_gap.h"

/* BLE Specific Includes */
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "services/gap/ble_svc_gap.h"

/* ===================== CONFIGURAÇÕES ===================== */
#define BUOY_ID_SHORT           0x80E3 // First 2 bytes of your UUID for identification
#define I2C_MASTER_SDA_IO       42
#define I2C_MASTER_SCL_IO       15
#define I2C_MASTER_NUM          I2C_NUM_0
#define MPU_ADDR                0x68

#define SAMPLE_HZ               20    
#define WAVE_SAMPLE_COUNT       2048  
#define SAMPLE_PERIOD_US        (1000000 / SAMPLE_HZ)
#define FREQ_MIN                0.10f 
#define FREQ_MAX                1.00f 
#define WELCH_WINDOWS           7     
#define WINDOW_SIZE             512   

static const char *TAG = "MAR_MONITOR_BLE";

/* BLE Packet Types */
#define TYPE_ENERGY             0x01
#define TYPE_BATTERY            0x02
#define TYPE_WAVE               0x03

/* Packed Structure for BLE Manufacturer Data */
typedef struct {
    uint8_t  packet_type; 
    uint16_t buoy_id;     
    float    data1;       
    float    data2;       
    float    data3;       
} __attribute__((packed)) ble_payload_t;

static uint8_t ble_addr_type;

/* RTC Memory */
RTC_DATA_ATTR struct {
    uint32_t bootCount;
} rtc_store = {0}; 

typedef struct {
    const char* id;
    adc_channel_t channel;
    float voltage_mv;
    bool is_pzt;
} harvester_t;

harvester_t harvesters[6] = {
    {.id = "em01", .channel = ADC_CHANNEL_1, .is_pzt = false},
    {.id = "em02", .channel = ADC_CHANNEL_2, .is_pzt = false},
    {.id = "em03", .channel = ADC_CHANNEL_3, .is_pzt = false},
    {.id = "pz01", .channel = ADC_CHANNEL_4, .is_pzt = true},
    {.id = "pz02", .channel = ADC_CHANNEL_5, .is_pzt = true},
    {.id = "pz03", .channel = ADC_CHANNEL_6, .is_pzt = true}
};

/* Global ADC Handle for optimized continuous reading */
static adc_oneshot_unit_handle_t adc_global_handle = NULL;

/* ===================== ADC & BATTERY ===================== */
static bool adc_calibration_init(adc_unit_t unit, adc_channel_t channel, adc_atten_t atten, adc_cali_handle_t *out_handle) {
    adc_cali_handle_t handle = NULL;
    esp_err_t ret = ESP_FAIL;
    bool calibrated = false;
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    if (!calibrated) {
        adc_cali_curve_fitting_config_t cali_config = { .unit_id = unit, .chan = channel, .atten = atten, .bitwidth = ADC_BITWIDTH_DEFAULT };
        ret = adc_cali_create_scheme_curve_fitting(&cali_config, &handle);
        if (ret == ESP_OK) calibrated = true;
    }
#endif
    *out_handle = handle;
    return calibrated;
}

/* Optimized: Reuses the global handle initialized in app_main */
float read_adc_mv_optimized(adc_channel_t channel, adc_atten_t atten) {
    if (adc_global_handle == NULL) return 0.0f;

    adc_oneshot_chan_cfg_t config = { .bitwidth = ADC_BITWIDTH_DEFAULT, .atten = atten };
    adc_oneshot_config_channel(adc_global_handle, channel, &config);

    int adc_raw = 0;
    adc_oneshot_read(adc_global_handle, channel, &adc_raw);
    
    return (float)(adc_raw * 1100) / 4095.0f; // Simple conversion
}

float read_battery_level(float *out_voltage) {
    float voltage_at_pin = read_adc_mv_optimized(ADC_CHANNEL_0, ADC_ATTEN_DB_12);
    float battery_voltage = (voltage_at_pin / 1000.0f) * 4.703f;
    *out_voltage = battery_voltage;
    float percentage = (battery_voltage - 3.3f) * 100.0f / (4.2f - 3.3f);
    return (percentage > 100) ? 100 : (percentage < 0) ? 0 : percentage;
}

/* ===================== MPU & DSP ===================== */
void mpu_init() {
    i2c_config_t conf = {
        .mode = I2C_MODE_MASTER,
        .sda_io_num = I2C_MASTER_SDA_IO,
        .scl_io_num = I2C_MASTER_SCL_IO,
        .sda_pullup_en = GPIO_PULLUP_ENABLE,
        .scl_pullup_en = GPIO_PULLUP_ENABLE,
        .master.clk_speed = 400000,
    };
    i2c_param_config(I2C_MASTER_NUM, &conf);
    i2c_driver_install(I2C_MASTER_NUM, conf.mode, 0, 0, 0);
    uint8_t pwr_mgmt[] = {0x6B, 0x01};
    i2c_master_write_to_device(I2C_MASTER_NUM, MPU_ADDR, pwr_mgmt, 2, 100); 
}

float perform_wave_analysis() {
    float *vReal = (float *)malloc(WAVE_SAMPLE_COUNT * sizeof(float));
    if (!vReal) return 0;
    
    // Simulate collection loop 
    for (int i = 0; i < 100; i++) { esp_rom_delay_us(1000); } 
    
    // Placeholder for your DSP logic
    float peak_psd = 0.42f; 

    // Read Harvesters utilizando o método otimizado
    for (int i = 0; i < 6; i++) {
        harvesters[i].voltage_mv = read_adc_mv_optimized(harvesters[i].channel, ADC_ATTEN_DB_6);
    }

    free(vReal);
    return peak_psd;
}

/* ===================== BLE LOGIC FINAL ===================== */
void ble_advertise_packet(ble_payload_t *payload) {
    struct ble_gap_adv_params adv_params = {0};
    struct ble_hs_adv_fields fields = {0};

    uint8_t mfg_buffer[sizeof(ble_payload_t) + 2];
    uint16_t company_id = 0xFFFF;
    
    memcpy(mfg_buffer, &company_id, 2);
    memcpy(mfg_buffer + 2, payload, sizeof(ble_payload_t));

    fields.mfg_data = mfg_buffer;
    fields.mfg_data_len = sizeof(mfg_buffer); 
    
    fields.name = (uint8_t *)"OCEAN_BUI";
    fields.name_len = 9;
    fields.name_is_complete = 1;

    // 1. Força a paragem da transmissão anterior para limpar o buffer do hardware
    ble_gap_adv_stop();
    vTaskDelay(pdMS_TO_TICKS(50)); // Pequeno intervalo síncrono para o controlador limpar o estado

    // 2. Aplica os novos campos de dados
    ble_gap_adv_set_fields(&fields);
    
    adv_params.conn_mode = BLE_GAP_CONN_MODE_NON;
    adv_params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    
    // Configuração de intervalo rápido para garantir captação imediata pelo gateway
    adv_params.itvl_min = BLE_GAP_ADV_ITVL_MS(100);
    adv_params.itvl_max = BLE_GAP_ADV_ITVL_MS(150);

    // 3. Inicia a nova transmissão contínua em background (BLE_HS_FOREVER)
    ble_gap_adv_start(ble_addr_type, NULL, BLE_HS_FOREVER, &adv_params, NULL, NULL); 
}

void on_sync(void) {
    ble_hs_util_ensure_addr(0);
    ble_hs_id_infer_auto(0, &ble_addr_type);
}

void host_task(void *param) {
    nimble_port_run();
    nimble_port_freertos_deinit();
}

/* ===================== APP MAIN FINAL ===================== */
void app_main(void) {
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    rtc_store.bootCount++;

    // 1. Inicializar Unidade Global do ADC e efetuar leituras dos sensores PRIMEIRO
    // Fazer a computação no início economiza energia, pois o rádio ainda está desligado.
    adc_oneshot_unit_init_cfg_t init_config = { .unit_id = ADC_UNIT_1 };
    adc_oneshot_new_unit(&init_config, &adc_global_handle);

    mpu_init(); 
    float peak_psd = perform_wave_analysis();
    float bat_v = 0;
    float bat_p = read_battery_level(&bat_v);

    // Fechar unidade do ADC para evitar qualquer conflito elétrico antes de ligar a RF
    if (adc_global_handle != NULL) {
        adc_oneshot_del_unit(adc_global_handle);
        adc_global_handle = NULL;
    }

    // 2. Inicializar o Stack BLE NimBLE
    nimble_port_init();
    ble_hs_cfg.sync_cb = on_sync;
    nimble_port_freertos_init(host_task);

    // CORREÇÃO CRÍTICA: Aguarda a estabilização e ativação interna do controlador BLE
    vTaskDelay(pdMS_TO_TICKS(800));

    // 3. Transmissão Sequencial dos Pacotes no Ar
    
    // Pacote A: Leituras de Energia (Tipo 1)
    ble_payload_t p_energy = {
        .packet_type = TYPE_ENERGY,
        .buoy_id = BUOY_ID_SHORT,
        .data1 = harvesters[0].voltage_mv, // EM01
        .data2 = harvesters[3].voltage_mv  // PZ01
    };
    ble_advertise_packet(&p_energy);
    vTaskDelay(pdMS_TO_TICKS(2500)); // Emite o Tipo 1 constantemente por 2.5s

    // Pacote B: Estado de Bateria (Tipo 2)
    ble_payload_t p_batt = {
        .packet_type = TYPE_BATTERY,
        .buoy_id = BUOY_ID_SHORT,
        .data1 = bat_p,
        .data2 = bat_v
    };
    ble_advertise_packet(&p_batt);
    vTaskDelay(pdMS_TO_TICKS(2500)); // Substitui e emite o Tipo 2 por 2.5s

    // Pacote C: Dados de Ondas (Tipo 3)
    ble_payload_t p_wave = {
        .packet_type = TYPE_WAVE,
        .buoy_id = BUOY_ID_SHORT,
        .data1 = peak_psd
    };
    ble_advertise_packet(&p_wave);
    vTaskDelay(pdMS_TO_TICKS(2500)); // Substitui e emite o Tipo 3 por 2.5s

    // 4. Encerrar o hardware de BLE de forma graciosa antes de desligar o chip
    ESP_LOGI(TAG, "A desativar emissões de rádio BLE...");
    ble_gap_adv_stop(); 
    vTaskDelay(pdMS_TO_TICKS(100));
    nimble_port_stop();
    nimble_port_deinit();

    vTaskDelay(pdMS_TO_TICKS(100)); // Margem para estabilização de barramento de energia do LDO

    // 5. Entrar em Deep Sleep eficiente
    ESP_LOGI(TAG, "Ciclo de transmissão concluído. Deep Sleep por 60s.");
    esp_deep_sleep(60 * 1000000);
}