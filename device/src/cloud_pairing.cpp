#include "cloud_pairing.h"
#include "gts_roots.h"
#include "identity.h"
#include "pairing_format.h"
#include <Arduino.h>
#include <WiFi.h>
#include <ESP_SSLClient.h>
#include <esp_mac.h>
#include <esp_random.h>
#include <cerrno>
#include <mbedtls/sha256.h>
#include <mbedtls/platform_util.h>

#ifdef SSLCLIENT_INSECURE_ONLY
#error Sauce Mode pairing requires certificate verification
#endif

static bool token(const char *s, size_t len, bool url) {
    if (!s || strlen(s) != len) return false;
    for (; *s; ++s) {
        if ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') ||
            (*s >= '0' && *s <= '9') || (url && (*s == '_' || *s == '-'))) continue;
        return false;
    }
    return true;
}

static int32_t readPairingEpoch(ESP_SSLClient &tls) {
    constexpr char key[] = "X-Tomato-Pairing-Epoch:";
    char line[96];
    size_t length = 0;
    const uint32_t started = millis();
    for (size_t consumed = 0; consumed < 4096 && millis() - started < 3000;) {
        const int value = tls.read();
        if (value < 0) {
            if (!tls.connected()) break;
            delay(5);
            continue;
        }
        ++consumed;
        if (value != '\n') {
            if (length < sizeof(line) - 1) line[length++] = static_cast<char>(value);
            continue;
        }
        if (length == 0 || (length == 1 && line[0] == '\r')) break;
        if (line[length - 1] == '\r') --length;
        line[length] = '\0';
        if (strncasecmp(line, key, sizeof(key) - 1) == 0) {
            char *end;
            errno = 0;
            const char *start = line + sizeof(key) - 1;
            const long epoch = strtol(start, &end, 10);
            if (!errno && end != start && !*end && epoch >= 0 && epoch <= INT32_MAX) {
                return static_cast<int32_t>(epoch);
            }
            return -1;
        }
        length = 0;
    }
    return -1;
}

static int postSigned(const char *path, const char *id, const char *signature, const char *body,
                      const char *extraHeaders = "", int32_t *pairingEpoch = nullptr) {
    const uint32_t began = millis();
    auto trace = [&](const char *stage) {
        Serial.printf("Sauce Mode pairing: %s +%lu ms heap=%lu largest=%lu\n", stage,
            (unsigned long)(millis()-began), ESP.getFreeHeap(), ESP.getMaxAllocHeap());
        return 0;
    };
    if (!WiFi.isConnected()) return trace("Wi-Fi disconnected");
    if (time(nullptr) < 1704067200) return trace("clock not ready");
    constexpr char host[] = "us-central1-tomato-69b63.cloudfunctions.net";
    WiFiClient tcp;
    tcp.setConnectionTimeout(7000);
    IPAddress ip;
    if (WiFi.hostByName(host, ip) != 1 || ip == IPAddress()) return trace("Functions DNS failed");
    trace("Functions DNS resolved");
    if (!tcp.connect(ip, 443)) {
        Serial.printf("Sauce Mode pairing: TCP errno=%d\n", errno);
        return trace("Functions TCP failed");
    }
    trace("Functions TCP connected; starting TLS");
    ESP_SSLClient tls;
    tls.setClient(&tcp, true);
    tls.setSSLVersion(BR_TLS12, BR_TLS12);
    constexpr int RecordBytes = 16384;
    // ESP_SSLClient 3.1.3 adds 325 bytes of receive-record overhead.
    constexpr int RecordAllocation = RecordBytes + 325;
    tls.setBufferSizes(RecordBytes, 512);
    tls.setCACert(gtsRoots);
    tls.setX509Time(time(nullptr));
    tls.setHandshakeTimeout(12);
    tls.setTimeout(7);
    // Error-level diagnostics while the BearSSL engine is still alive; don't
    // call getLastSSLError after a failed handshake has released the engine.
    tls.setDebugLevel(esp_ssl_debug_error);
    if (ESP.getMaxAllocHeap() < RecordAllocation) {
        trace("insufficient contiguous heap for TLS record");
        return PairingLowMemory;
    }
    if (!tls.connect(host, 443)) { // reuse TCP, preserve hostname for SNI and X.509
        return trace("Functions TLS failed");
    }
    tls.setDebugLevel(esp_ssl_debug_none);
    trace("verified TLS");
    char request[512];
    const size_t bodyLength = strlen(body);
    const int n = snprintf(request, sizeof(request),
        "POST /pairingSessions/%s HTTP/1.1\r\nHost: %s\r\n"
        "X-Tomato-Device: %s\r\nX-Tomato-Signature: %s\r\n%s"
        "Content-Type: application/json\r\nContent-Length: %u\r\nConnection: close\r\n\r\n",
        path, host, id, signature, extraHeaders, unsigned(bodyLength));
    if (n <= 0 || size_t(n) >= sizeof(request) || tls.print(request) != size_t(n) ||
        tls.print(body) != bodyLength) return trace("request write failed");
    trace("request sent");
    char prefix[14]{};
    size_t used = 0;
    const uint32_t start = millis();
    while (used < 13 && millis()-start < 7000) {
        int count = tls.read(reinterpret_cast<uint8_t *>(prefix+used), 13-used);
        if (count > 0) used += count;
        else if (!tls.connected()) break;
        else delay(5);
    }
    if (used != 13 || strncmp(prefix, "HTTP/1.", 7) ||
        (prefix[7]!='0' && prefix[7]!='1') || prefix[8]!=' ' || prefix[12]!=' ' ||
        !isdigit(prefix[9]) || !isdigit(prefix[10]) || !isdigit(prefix[11])) {
        Serial.printf("Sauce Mode pairing: status prefix bytes=%u/13\n", unsigned(used));
        return trace("no valid HTTP status; check account link");
    }
    const int code = atoi(prefix+9);
    const char *operation = strcmp(path, "device/status") == 0 ? "link status" :
                            strcmp(path, "device/activities") == 0 ? "activities" :
                            strcmp(path, "device/sessions") == 0 ? "session" :
                            strcmp(path, "device/timer") == 0 ? "timer" :
                            strcmp(path, "browser/device") == 0 ? "browser" : "app";
    Serial.printf("Sauce Mode pairing: Functions HTTP %d (%s)\n", code, operation);
    if (code == 200 && pairingEpoch) *pairingEpoch = readPairingEpoch(tls);
    if (code >= 400) {
        // Never print arbitrary response bytes (headers/body may contain identifiers).
        // Recognize only fixed JSON error values produced by our own backend.
        static const char *const errors[] = {"invalid-device-proof","device-mismatch",
            "invalid-ticket","invalid-ticket-format","device-auth-required","session-expired",
            "unknown-session","session-closed","user-already-linked","device-unavailable",
            "invalid-browser-code","device-not-enrolled","invalid-key","not-found","internal",
            "device-link-changed","invalid-activities","activity-sync-stale","activity-revision-conflict",
            "invalid-focus-session","session-id-conflict","invalid-timer-state"};
        char window[96]{};
        size_t filled = 0, total = 0;
        const uint32_t since = millis();
        while (total < 8192 && millis()-since < 2000) {
            int c = tls.read();
            if (c < 0) {
                if (!tls.connected()) break;
                delay(5); continue;
            }
            ++total;
            if (filled == sizeof(window)-1) {
                memmove(window, window+1, filled-1); --filled;
            }
            window[filled++] = char(c);
            window[filled] = 0;
            if (c != '}') continue;
            for (auto error : errors) {
                char pattern[64];
                snprintf(pattern,sizeof(pattern),"{\"error\":\"%s\"}",error);
                if (strstr(window,pattern)) {
                    Serial.printf("Sauce Mode pairing: backend error=%s\n", error);
                    return code;
                }
            }
        }
    }
    return code;
}

static bool readDeviceId(char (&id)[20]) {
    uint8_t mac[6];
    if (esp_efuse_mac_get_default(mac) != ESP_OK) return false;
    char suffix[13];
    tomato::hex(mac, suffix);
    snprintf(id, sizeof(id), "Tomato-%s", suffix);
    return true;
}

static bool digestText(const char *value, char (&hash)[65]) {
    uint8_t digest[32];
    if (mbedtls_sha256(reinterpret_cast<const uint8_t *>(value), strlen(value), digest, 0) != 0) return false;
    tomato::hex(digest, hash);
    for (char &c : hash) if (c >= 'A' && c <= 'F') c += 'a'-'A';
    return true;
}

static bool signText(const char *message, char (&signature)[129]) {
    uint8_t digest[32], bytes[64];
    if (mbedtls_sha256(reinterpret_cast<const uint8_t *>(message), strlen(message), digest, 0) != 0 ||
        !signDeviceDigest(digest, bytes)) return false;
    tomato::hex(bytes, signature);
    return true;
}

int completeCloudPairing(const char *sid, const char *ticket) {
    if (!token(sid, 20, false) || !token(ticket, 43, true)) return 0;
    char id[20], hash[65], signature[129], message[160];
    if (!readDeviceId(id) || !digestText(ticket, hash)) return 0;
    snprintf(message, sizeof(message), "tomato/pairing/complete/v1\n%s\n%s\n%s", sid, id, hash);
    if (!signText(message, signature)) return 0;
    char path[32], body[58];
    snprintf(path, sizeof(path), "%s/complete", sid);
    snprintf(body, sizeof(body), "{\"ticket\":\"%s\"}", ticket);
    const int status = postSigned(path, id, signature, body);
    mbedtls_platform_zeroize(body, sizeof(body));
    return status;
}

bool createBrowserPairing(BrowserPairingRequest &request, char (&url)[BrowserPairingUrlSize]) {
    uint8_t random[16];
    char code[33], message[150];
    esp_fill_random(random, sizeof(random));
    tomato::hex(random, code);
    request.expiresAt = time(nullptr) + 300;
    const bool prepared = readDeviceId(request.id) && digestText(code, request.hash);
    if (prepared) {
        snprintf(message, sizeof(message), "tomato/pairing/browser/v1\n%s\n%s\n%lld",
                 request.id, request.hash, static_cast<long long>(request.expiresAt));
        snprintf(url, sizeof(url), "https://tomato-69b63.firebaseapp.com/pair/#%s.%s", request.id, code);
    }
    mbedtls_platform_zeroize(random, sizeof(random));
    mbedtls_platform_zeroize(code, sizeof(code));
    return prepared && signText(message, request.signature);
}

int postBrowserPairing(const BrowserPairingRequest &request) {
    char body[120];
    snprintf(body, sizeof(body), "{\"hash\":\"%s\",\"expiresAt\":%lld}", request.hash,
             static_cast<long long>(request.expiresAt));
    return postSigned("browser/device", request.id, request.signature, body);
}

int readCloudDeviceLink(int32_t &epoch) {
    char id[20], signature[129], message[72], body[32];
    if (!readDeviceId(id)) return 0;
    const auto now = static_cast<long long>(time(nullptr));
    snprintf(message, sizeof(message), "tomato/device/status/v1\n%s\n%lld", id, now);
    if (!signText(message, signature)) return 0;
    snprintf(body, sizeof(body), "{\"now\":%lld}", now);
    return postSigned("device/status", id, signature, body, "", &epoch);
}

static int uploadSigned(const char *path, const char *operation, int32_t epoch, const char *body) {
    char id[20], signature[129], bodyHash[65], message[164], headers[84];
    if (!readDeviceId(id) || !digestText(body, bodyHash)) return 0;
    const auto now = static_cast<long long>(time(nullptr));
    snprintf(message, sizeof(message), "tomato/%s/v1\n%s\n%ld\n%lld\n%s", operation, id,
             static_cast<long>(epoch), now, bodyHash);
    if (!signText(message, signature)) return 0;
    snprintf(headers, sizeof(headers), "X-Tomato-Pairing-Epoch: %ld\r\nX-Tomato-Time: %lld\r\n",
             static_cast<long>(epoch), now);
    return postSigned(path, id, signature, body, headers);
}

int uploadCloudActivities(int32_t epoch, const char *body) {
    return uploadSigned("device/activities", "activities/sync", epoch, body);
}

int uploadCloudFocusSession(int32_t epoch, const char *body) {
    return uploadSigned("device/sessions", "sessions/upload", epoch, body);
}

int uploadCloudTimerState(int32_t epoch, const char *body) {
    return uploadSigned("device/timer", "timer/state", epoch, body);
}
