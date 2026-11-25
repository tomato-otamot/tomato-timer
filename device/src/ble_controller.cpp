// The pinned Arduino SDK builds protocomm's simple_ble_start for dual mode.
// Its precompiled transport calls both IDF entry points directly, so changing
// an application sdkconfig define would not change the controller it starts.
#include <esp_bt.h>
#include <esp32-hal-bt.h>

extern "C" esp_err_t __real_esp_bt_controller_init(esp_bt_controller_config_t *);
extern "C" esp_err_t __real_esp_bt_controller_enable(esp_bt_mode_t);

extern "C" esp_err_t __wrap_esp_bt_controller_init(esp_bt_controller_config_t *cfg) {
    if (!cfg || cfg->mode == ESP_BT_MODE_CLASSIC_BT) return ESP_ERR_INVALID_ARG;
    if (!btMemRelease(BT_MODE_CLASSIC_BT)) return ESP_ERR_INVALID_STATE;
    cfg->mode = ESP_BT_MODE_BLE;
    cfg->ble_max_conn = 1; // one phone provisions the board at a time
    return __real_esp_bt_controller_init(cfg);
}

extern "C" esp_err_t __wrap_esp_bt_controller_enable(esp_bt_mode_t mode) {
    if (mode != ESP_BT_MODE_BTDM && mode != ESP_BT_MODE_BLE) return ESP_ERR_INVALID_ARG;
    return __real_esp_bt_controller_enable(ESP_BT_MODE_BLE);
}
