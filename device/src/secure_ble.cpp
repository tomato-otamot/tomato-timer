#include "secure_ble.h"
#include <Arduino.h>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <esp32-hal-alloc-ble-mem.h>
#include <esp_srp.h>
#include <protocomm.h>
#include <protocomm_ble.h>
#include <protocomm_security2.h>
#include <mbedtls/platform_util.h>
#include "wifi_setup.h"

static protocomm_security2_params_t params{};
static const char *identity;
static protocomm_t *transport;
static std::atomic<AppSetup> setupState{AppSetup::Off};
static std::atomic<bool> verified{false};
static std::atomic<uint32_t> verifiedSession{UINT32_MAX};
bool peerVerified() { return verified.load(); }

bool prepareAppSetup(const char *name, const char *password) {
    char *salt = nullptr, *verifier = nullptr;
    int len = 0;
    if (esp_srp_gen_salt_verifier(name, strlen(name), password, strlen(password),
            &salt, 16, &verifier, &len) != ESP_OK) return false;
    params = {salt, 16, verifier, static_cast<uint16_t>(len)};
    identity = name;
    return true;
}

// Protocomm authenticates/decrypts before dispatching application handlers.
static esp_err_t identify(uint32_t session, const uint8_t *input, ssize_t size,
        uint8_t **out, ssize_t *outSize, void *) {
    if (size != 2 || memcmp(input, "id", 2)) return ESP_ERR_INVALID_ARG;
    *outSize = strlen(identity);
    *out = reinterpret_cast<uint8_t *>(strdup(identity));
    if (!*out) return ESP_ERR_NO_MEM;
    verifiedSession = session;
    verified = true;
    return ESP_OK;
}

static esp_err_t network(uint32_t session, const uint8_t *input, ssize_t size,
        uint8_t **out, ssize_t *outSize, void *) {
    if (!verified || verifiedSession != session) return ESP_ERR_INVALID_STATE;
    char status[48];
    const char *reply = "invalid|";
    if (size == 1 && (input[0] == 3 || input[0] == 4)) {
        uint8_t result[180];
        *outSize = networkScan(input[0] == 3, result);
        *out = static_cast<uint8_t *>(malloc(*outSize));
        if (!*out) return ESP_ERR_NO_MEM;
        memcpy(*out, result, *outSize);
        return ESP_OK;
    } else if (size == 1 && input[0] == 0) {
        wifiReport(status);
        reply = status;
    } else if (size > 0 && input[0] == 2) {
        reply = queuePairing(input + 1, size - 1);
    } else {
        tomato::Network n{};
        if (size > 0 && tomato::decodeNetwork(input, size, n)) reply = submitNetwork(n);
        mbedtls_platform_zeroize(&n, sizeof(n));
    }
    *out = reinterpret_cast<uint8_t *>(strdup(reply));
    *outSize = strlen(reply);
    return *out ? ESP_OK : ESP_ERR_NO_MEM;
}

static void disconnected(void *, esp_event_base_t, int32_t, void *) {
    verifiedSession = UINT32_MAX;
    verified = false;
}

static bool startSecureBle() {
    auto event = esp_event_loop_create_default();
    if (event != ESP_OK && event != ESP_ERR_INVALID_STATE) return false;
    if (esp_event_handler_register(PROTOCOMM_TRANSPORT_BLE_EVENT,
        PROTOCOMM_TRANSPORT_BLE_DISCONNECTED, disconnected, nullptr) != ESP_OK) return false;
    static protocomm_ble_name_uuid_t endpoints[] = {{"prov-session", 0xff51}, {"tomato-id", 0xff54}, {"tomato-wifi", 0xff55}};
    static protocomm_ble_config_t cfg{};
    // Tomato UUID in BLE wire (least significant byte first) order.
    const uint8_t uuid[] = {1,0,0,0xf0,0xca,0xcd,0x3b,0x97,2,0x4f,0x1c,0x85,0,0xf1,0x9a,0x80};
    memcpy(cfg.service_uuid, uuid, sizeof(uuid));
    strcpy(cfg.device_name, identity);
    cfg.nu_lookup = endpoints;
    cfg.nu_lookup_count = sizeof(endpoints)/sizeof(endpoints[0]);
    auto *pc = protocomm_new();
    if (!pc || protocomm_ble_start(pc, &cfg) != ESP_OK) {
        if (pc) protocomm_delete(pc);
        esp_event_handler_unregister(PROTOCOMM_TRANSPORT_BLE_EVENT,
            PROTOCOMM_TRANSPORT_BLE_DISCONNECTED, disconnected);
        return false;
    }
    int version = 0;
    uint8_t patch = 0;
    if (protocomm_set_security(pc, "prov-session", &protocomm_security2, &params) == ESP_OK &&
        protocomm_get_sec_version(pc, &version, &patch) == ESP_OK && version == 2 && patch == 1 &&
        protocomm_add_endpoint(pc, "tomato-id", identify, nullptr) == ESP_OK &&
        protocomm_add_endpoint(pc, "tomato-wifi", network, nullptr) == ESP_OK) {
        transport = pc;
        return true;
    }
    protocomm_ble_stop(pc);
    protocomm_delete(pc);
    esp_event_handler_unregister(PROTOCOMM_TRANSPORT_BLE_EVENT,
        PROTOCOMM_TRANSPORT_BLE_DISCONNECTED, disconnected);
    return false;
}

AppSetup appSetupStatus() { return setupState.load(); }

void openAppSetup() {
    auto expected = AppSetup::Off;
    setupState.compare_exchange_strong(expected, AppSetup::Starting);
}

void closeAppSetup() {
    const auto current = setupState.load();
    if (current == AppSetup::Open) setupState = AppSetup::Closing;
    if (current == AppSetup::Failed) setupState = AppSetup::Off;
}

void serviceAppSetup() {
    const auto current = setupState.load();
    if (current == AppSetup::Starting) {
        setupState = identity && startSecureBle() ? AppSetup::Open : AppSetup::Failed;
    } else if (current == AppSetup::Closing) {
        if (protocomm_ble_stop(transport) != ESP_OK) {
            // Keep the app setup screen open if the transport could not be stopped.
            Serial.println("Sauce Mode: could not stop Bluetooth setup.");
            setupState = AppSetup::Open;
            return;
        }
        esp_event_handler_unregister(PROTOCOMM_TRANSPORT_BLE_EVENT,
            PROTOCOMM_TRANSPORT_BLE_DISCONNECTED, disconnected);
        disconnected(nullptr, nullptr, 0, nullptr);
        protocomm_delete(transport);
        transport = nullptr;
        setupState = AppSetup::Off;
        Serial.printf("Tomato Bluetooth stopped: heap=%lu largest=%lu\n",
                      ESP.getFreeHeap(), ESP.getMaxAllocHeap());
    }
}
