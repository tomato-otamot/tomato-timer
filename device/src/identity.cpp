#include "identity.h"
#include "pairing_format.h"
#include <Arduino.h>
#include <esp_random.h>
#include <nvs.h>
#include <mbedtls/ecp.h>
#include <mbedtls/ecdsa.h>
#include <mbedtls/platform_util.h>

static int randomBytes(void *, unsigned char *out, size_t len) {
    esp_fill_random(out, len);
    return 0;
}

bool signDeviceDigest(const uint8_t (&digest)[32], uint8_t (&signature)[64]) {
    nvs_handle_t store;
    if (nvs_open("tomato-id", NVS_READONLY, &store) != ESP_OK) return false;
    uint8_t scalar[32]{};
    size_t size = sizeof(scalar);
    bool ok = nvs_get_blob(store, "p256-v1", scalar, &size) == ESP_OK && size == sizeof(scalar);
    nvs_close(store);
    mbedtls_ecp_group group;
    mbedtls_mpi d, r, s;
    mbedtls_ecp_group_init(&group);
    mbedtls_mpi_init(&d); mbedtls_mpi_init(&r); mbedtls_mpi_init(&s);
    ok = ok && mbedtls_ecp_group_load(&group, MBEDTLS_ECP_DP_SECP256R1) == 0 &&
         mbedtls_mpi_read_binary(&d, scalar, sizeof(scalar)) == 0 &&
         mbedtls_ecp_check_privkey(&group, &d) == 0 &&
         mbedtls_ecdsa_sign(&group, &r, &s, &d, digest, sizeof(digest), randomBytes, nullptr) == 0 &&
         mbedtls_mpi_write_binary(&r, signature, 32) == 0 &&
         mbedtls_mpi_write_binary(&s, signature + 32, 32) == 0;
    mbedtls_platform_zeroize(scalar, sizeof(scalar));
    mbedtls_mpi_free(&d); mbedtls_mpi_free(&r); mbedtls_mpi_free(&s);
    mbedtls_ecp_group_free(&group);
    return ok;
}

bool loadIdentity() {
    nvs_handle_t store;
    if (nvs_open("tomato-id", NVS_READWRITE, &store) != ESP_OK) return false;

    uint8_t scalar[32]{}, publicKey[65]{};
    size_t length = sizeof(scalar);
    esp_err_t status = nvs_get_blob(store, "p256-v1", scalar, &length);
    bool create = status == ESP_ERR_NVS_NOT_FOUND;
    mbedtls_ecp_group group;
    mbedtls_mpi secret;
    mbedtls_ecp_point point;
    mbedtls_ecp_group_init(&group);
    mbedtls_mpi_init(&secret);
    mbedtls_ecp_point_init(&point);

    bool ok = (create || (status == ESP_OK && length == sizeof(scalar))) &&
        mbedtls_ecp_group_load(&group, MBEDTLS_ECP_DP_SECP256R1) == 0;
    if (ok && create) {
        ok = mbedtls_ecp_gen_privkey(&group, &secret, randomBytes, nullptr) == 0 &&
             mbedtls_mpi_write_binary(&secret, scalar, sizeof(scalar)) == 0;
    } else if (ok) {
        ok = mbedtls_mpi_read_binary(&secret, scalar, sizeof(scalar)) == 0 &&
             mbedtls_ecp_check_privkey(&group, &secret) == 0;
    }
    if (ok) {
        ok = mbedtls_ecp_mul(&group, &point, &secret, &group.G, randomBytes, nullptr) == 0 &&
             mbedtls_ecp_point_write_binary(&group, &point, MBEDTLS_ECP_PF_UNCOMPRESSED,
                 &length, publicKey, sizeof(publicKey)) == 0 && length == sizeof(publicKey);
    }
    if (ok && create) {
        ok = nvs_set_blob(store, "p256-v1", scalar, sizeof(scalar)) == ESP_OK &&
             nvs_commit(store) == ESP_OK;
    }
    nvs_close(store);
    mbedtls_platform_zeroize(scalar, sizeof(scalar));
    mbedtls_mpi_free(&secret);
    mbedtls_ecp_point_free(&point);
    mbedtls_ecp_group_free(&group);
    if (ok) {
        char encoded[131];
        tomato::hex(publicKey, encoded);
        Serial.printf("Enrollment public key (P-256 SEC1): %s\n", encoded);
    }
    return ok;
}
