#include "wifi_setup.h"
#include "browser_pairing.h"
#include "activities.h"
#include "activity_editor.h"
#include "device_link.h"
#include "focus_sessions.h"
#include "secure_ble.h"
#include "cloud_pairing.h"
#include "wifi_portal.h"
#include <Arduino.h>
#include <WiFi.h>
#include <Preferences.h>
#include <atomic>
#include <ESP_SSLClient.h>
#include "gts_roots.h"
#ifdef SSLCLIENT_INSECURE_ONLY
#error Tomato requires full X.509 validation
#endif
#include <mbedtls/platform_util.h>
#include <ctime>

using WifiCredentials = tomato::Network;
// The worker keeps the queue and signing frames on its stack during BearSSL handshakes.
static constexpr uint32_t WifiWorkerStackBytes = 16 * 1024;
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static WifiCredentials mailbox{};
static bool pending, working;
static std::atomic<uint8_t> lastDisconnect;
static std::atomic<const char *> joinFailure{"Could not connect. Check the Wi-Fi settings and try again."};
static const char *setupName;
static const char *setupPassword;
static Hotspot hotspot = Hotspot::Off;

Hotspot setupHotspot() {
    portENTER_CRITICAL(&lock);
    const auto result = hotspot;
    portEXIT_CRITICAL(&lock);
    return result;
}

void setSetupHotspot(bool open) {
    portENTER_CRITICAL(&lock);
    if (open && (hotspot == Hotspot::Off || hotspot == Hotspot::Failed)) hotspot = Hotspot::Starting;
    if (!open && hotspot == Hotspot::Open) hotspot = Hotspot::Closing;
    portEXIT_CRITICAL(&lock);
}

static void serviceHotspot() {
    const auto request = setupHotspot();
    if (request != Hotspot::Off && request != Hotspot::Failed) ActivityEditor::stop();
    auto result = request;
    if (request == Hotspot::Starting) {
        result = openWifiPortal(setupName, setupPassword) ? Hotspot::Open : Hotspot::Failed;
    } else if (request == Hotspot::Closing) {
        closeWifiPortal();
        result = Hotspot::Off;
    } else if (request == Hotspot::Open && !pollWifiPortal()) {
        result = Hotspot::Off;
    }
    if (result == request) return;
    portENTER_CRITICAL(&lock);
    if (hotspot == request) hotspot = result;
    portEXIT_CRITICAL(&lock);
}
static const char *state = "idle";
static char addr[16]{};
struct Claim { char sid[21], ticket[44]; };
static Claim claim{};
static bool claiming;
static bool scanPending, scanning;
// First byte: 0 pending, 1 complete, 2 unavailable. Then length-prefixed SSIDs.
static uint8_t scanResult[180] = {2};
static size_t scanSize = 1;
size_t networkScan(bool start, uint8_t (&out)[180]) {
    portENTER_CRITICAL(&lock);
    if (start && !scanning && !scanPending) {
        if (working || pending || claiming || claim.sid[0]) {
            portEXIT_CRITICAL(&lock);
            out[0] = 2;
            return 1;
        }
        scanPending = true;
        scanResult[0] = 0;
        scanSize = 1;
    }
    size_t n = scanSize;
    memcpy(out, scanResult, n);
    portEXIT_CRITICAL(&lock);
    return n;
}

static void scanNearby() {
    uint8_t result[180] = {1};
    size_t size = 1;
    int count = WiFi.scanNetworks();
    if (count < 0) result[0] = 2;
    for (int i=0; i<count; ++i) {
        auto auth = WiFi.encryptionType(i);
        if (auth != WIFI_AUTH_WPA_PSK && auth != WIFI_AUTH_WPA2_PSK &&
            auth != WIFI_AUTH_WPA_WPA2_PSK && auth != WIFI_AUTH_WPA2_WPA3_PSK) continue;
        auto name = WiFi.SSID(i);
        size_t n = name.length();
        if (!n || n>32 || size+1+n>sizeof(result)) continue;
        bool seen = false;
        for (size_t p=1; p<size; p+=1+result[p])
            if (result[p]==n && !memcmp(result+p+1,name.c_str(),n)) seen=true;
        if (seen) continue;
        result[size++] = n;
        memcpy(result+size,name.c_str(),n);
        size += n;
    }
    WiFi.scanDelete();
    portENTER_CRITICAL(&lock);
    memcpy(scanResult,result,size);
    scanSize=size;
    scanning=false;
    portEXIT_CRITICAL(&lock);
}

const char *queuePairing(const uint8_t *p, size_t n) {
    if (n != 63) return "invalid|";
    for (size_t i=0; i<n; ++i) {
        const auto c=p[i];
        if (!(c>='A' && c<='Z') && !(c>='a' && c<='z') && !(c>='0' && c<='9') &&
            !(i>=20 && (c=='_' || c=='-'))) return "invalid|";
    }
    portENTER_CRITICAL(&lock);
    bool ok = !pending && !working && !claiming && !claim.sid[0] && !scanPending && !scanning && !strcmp(state, "ready");
    if (ok) {
        memcpy(claim.sid,p,20);
        memcpy(claim.ticket,p+20,43);
    }
    portEXIT_CRITICAL(&lock);
    return ok ? "queued|" : "busy|";
}

static void publish(const char *code, const char *ip = "") {
    portENTER_CRITICAL(&lock);
    state = code;
    strlcpy(addr, ip, sizeof(addr));
    portEXIT_CRITICAL(&lock);
    Serial.printf("Tomato Wi-Fi: %s %s\n", code, ip); // fixed state + local IP only
}

void wifiReport(char (&out)[48]) {
    char ip[16];
    portENTER_CRITICAL(&lock);
    const char *code = state;
    memcpy(ip, addr, sizeof(ip));
    portEXIT_CRITICAL(&lock);
    snprintf(out, sizeof(out), "%s|%s", code, ip);
}

const char *wifiJoinFailure() { return joinFailure.load(); }

const char *submitNetwork(const WifiCredentials &network) {
    portENTER_CRITICAL(&lock);
    const bool busy = pending || working || claiming || claim.sid[0] || scanPending || scanning;
    if (!busy) {
        mailbox = network;
        pending = true;
        state = "joining";
        addr[0] = 0;
    }
    portEXIT_CRITICAL(&lock);
    return busy ? "busy|" : "joining|";
}

static bool clockReady() {
    // A trust-checked TLS connection needs a plausible wall clock.
    // Start SNTP once. Reinitializing on every retry cancels its own retries.
    static bool clockStarted;
    if (!clockStarted) {
        configTime(0, 0, "time.google.com", "pool.ntp.org", "time.cloudflare.com");
        clockStarted = true;
    }
    return time(nullptr) >= 1704067200;
}

static bool probe() {
    WiFiClient tcp;
    tcp.setConnectionTimeout(7000);
    ESP_SSLClient tls;
    tls.setClient(&tcp, true);
    tls.setSSLVersion(BR_TLS12, BR_TLS12);
    tls.setBufferSizes(16384, 512); // single shared record buffer in half-duplex mode
    tls.setCACert(gtsRoots);
    tls.setX509Time(time(nullptr));
    tls.setHandshakeTimeout(12);
    tls.setTimeout(7);
    tls.setDebugLevel(esp_ssl_debug_error);
    if (!tls.connect("firestore.googleapis.com", 443)) {
        // The TLS engine may already have been released after a failed connect.
        Serial.printf("Tomato HTTPS: TLS connect failed; free_heap=%lu largest_block=%lu\n",
                      ESP.getFreeHeap(), ESP.getMaxAllocHeap());
        return false;
    }
    static constexpr char request[] =
        "GET /v1/projects/tomato-69b63/databases/(default)/documents/userDeviceLinks/tomato-connectivity-probe HTTP/1.1\r\n"
        "Host: firestore.googleapis.com\r\nConnection: close\r\n\r\n";
    if (tls.print(request) != sizeof(request)-1) return false;
    // Only read the fixed HTTP status prefix; never buffer a document body.
    char prefix[14]{};
    size_t used = 0;
    const uint32_t start = millis();
    while (used < sizeof(prefix)-1 && millis()-start < 7000) {
        int n = tls.read(reinterpret_cast<uint8_t *>(prefix+used), sizeof(prefix)-1-used);
        if (n > 0) used += n;
        else if (!tls.connected()) break;
        else delay(5);
    }
    int code = 0;
    if (used == 13 && !strncmp(prefix, "HTTP/1.", 7) &&
        (prefix[7]=='0' || prefix[7]=='1') && prefix[8]==' ' && prefix[12]==' ' &&
        isdigit(prefix[9]) && isdigit(prefix[10]) && isdigit(prefix[11]))
        code = atoi(prefix+9);
    Serial.printf("Tomato HTTPS: verified TLS, HTTP %d\n", code);
    // No data or credentials are needed: a denial over verified TLS is a
    // positive reachability result, not evidence of authorization/ownership.
    return code == 200 || code == 401 || code == 403 || code == 404;
}

static bool store(WifiCredentials &n, bool write) {
    Preferences p;
    if (!p.begin("tomato-net", !write)) return false;
    bool ok = write ? p.putBytes("last-good", &n, sizeof(n)) == sizeof(n)
                    : p.isKey("last-good") && p.getBytesLength("last-good") == sizeof(n) &&
                      p.getBytes("last-good", &n, sizeof(n)) == sizeof(n);
    p.end();
    return ok && n.ssid[0] && !n.ssid[32] && !n.password[63] && strlen(n.password)>=8;
}

enum class JoinResult { Connected, Failed, Interrupted };

static JoinResult join(const WifiCredentials &n, bool supplied) {
    publish("joining");
    // Keep the station interface alive between attempts. Disconnect the
    // previous association before applying candidate credentials.
    if (!WiFi.STA.begin() ||
        (WiFi.STA.connected() && !WiFi.disconnect(false, false, 1500))) {
        Serial.println("Tomato Wi-Fi: could not prepare the station interface.");
        joinFailure = "The board could not start Wi-Fi. Restart and try again.";
        publish("join-failed");
        return JoinResult::Failed;
    }
    lastDisconnect = 0;
    const bool startedJoin = WiFi.STA.connect(n.ssid, n.password);
    const uint32_t started = millis();
    while (startedJoin && millis() - started < 20000) {
        if (WiFi.isConnected() && WiFi.STA.hasIP() && WiFi.SSID() == n.ssid) {
            return JoinResult::Connected;
        }
        if (!supplied && (setupHotspot() == Hotspot::Starting || appSetupStatus() == AppSetup::Starting)) {
            WiFi.disconnect(false, false);
            publish("idle");
            return JoinResult::Interrupted;
        }
        delay(100);
    }
    const auto status = WiFi.status();
    const uint8_t reason = lastDisconnect.load();
    const bool associated = WiFi.STA.connected();
    const char *description = reason ? WiFi.STA.disconnectReasonName(static_cast<wifi_err_reason_t>(reason)) :
                                      "no disconnect event";
    Serial.printf("Tomato Wi-Fi: join details: started=%d status=%d reason=%u (%s) associated=%d has-ip=%d\n",
                  startedJoin, int(status), unsigned(reason), description, associated, WiFi.STA.hasIP());
    if (!startedJoin) {
        joinFailure = "The board could not start the connection. Try again.";
    } else if (associated && !WiFi.STA.hasIP()) {
        joinFailure = "Wi-Fi joined, but the router did not assign an IP address.";
    } else if (reason == WIFI_REASON_AUTH_FAIL || reason == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT ||
               reason == WIFI_REASON_HANDSHAKE_TIMEOUT) {
        joinFailure = "Wi-Fi authentication failed. Check the password and router security.";
    } else {
        joinFailure = "Could not connect. Check the Wi-Fi settings and try again.";
    }
    WiFi.disconnect(false, false);
    publish(status == WL_NO_SSID_AVAIL ? "not-found" : "join-failed");
    return JoinResult::Failed;
}

static void serviceSetup() {
    serviceHotspot();
    serviceAppSetup();
    const auto hotspot = setupHotspot();
    bool canSync = false;
    if (hotspot == Hotspot::Off || hotspot == Hotspot::Failed) {
        ActivityEditor::poll();
        if (appSetupStatus() == AppSetup::Off) {
            const bool networkReady = WiFi.isConnected() && clockReady();
            serviceBrowserPairing(networkReady);
            if (networkReady && !browserPairingInProgress()) {
                refreshDeviceLink();
                canSync = true;
            }
        }
    }
    FocusSessions::service(canSync);
    if (canSync) Activities::sync();
}

static void wifiWorker(void *) {
    WifiCredentials current{};
    bool saved = store(current, false);
    bool retry = saved;
    uint32_t next = millis();
    WiFi.persistent(false); // driver uses RAM; save only after DHCP succeeds
    WiFi.setAutoReconnect(false);
    WiFi.onEvent([](arduino_event_id_t, arduino_event_info_t info) {
        if (info.wifi_sta_disconnected.reason != WIFI_REASON_ASSOC_LEAVE) {
            lastDisconnect = info.wifi_sta_disconnected.reason;
        }
    }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
    for (;;) {
        serviceSetup();
        Claim job{};
        const bool stationConnected = WiFi.isConnected();
        portENTER_CRITICAL(&lock);
        if (scanPending) {
            scanning=true;
            scanPending=false;
            portEXIT_CRITICAL(&lock);
            scanNearby();
            continue;
        }
        if (claim.sid[0]) {
            job = claim;
            claiming = true;
            mbedtls_platform_zeroize(&claim, sizeof(claim));
        }
        bool supplied = pending;
        const bool portalOpen = hotspot == Hotspot::Open || hotspot == Hotspot::Closing;
        bool run = supplied || (retry && (!portalOpen || stationConnected) && int32_t(millis()-next)>=0);
        WifiCredentials candidate{};
        if (supplied) {
            candidate = mailbox;
            mbedtls_platform_zeroize(&mailbox, sizeof(mailbox));
            pending = false;
        }
        working = run;
        portEXIT_CRITICAL(&lock);
        if (job.sid[0]) {
            int status = completeCloudPairing(job.sid, job.ticket);
            mbedtls_platform_zeroize(&job, sizeof(job));
            Serial.printf("Tomato pairing: completion HTTP %d\n", status);
            if (status == 200) confirmDeviceLink();
            portENTER_CRITICAL(&lock);
            claiming = false;
            portEXIT_CRITICAL(&lock);
        }
        if (!run) {
            delay(setupHotspot() == Hotspot::Open ? 15 : 150);
            continue;
        }

        bool connected = !supplied && WiFi.isConnected();
        bool interrupted = false;
        if (!connected) {
            const auto result = join(supplied ? candidate : current, supplied);
            connected = result == JoinResult::Connected;
            interrupted = result == JoinResult::Interrupted;
        }
        bool healthy = false;
        bool waitingForClock = false;
        if (connected) {
            auto ip = WiFi.localIP().toString();
            if (supplied && !store(candidate, true)) {
                publish("save-failed", ip.c_str());
                WiFi.disconnect(false, false);
                connected = false;
                retry = saved;
            } else {
                if (supplied) {
                    current = candidate;
                    saved = true;
                }
                if (!clockReady()) {
                    waitingForClock = true;
                    if (supplied || strcmp(state, "waiting-for-time") != 0)
                        publish("waiting-for-time", ip.c_str());
                } else {
                    publish("checking", ip.c_str());
                    healthy = probe();
                    if (!WiFi.isConnected()) publish("link-lost");
                    else publish(healthy ? "ready" : "backend-unreachable", ip.c_str());
                }
                retry = true;
            }
        } else retry = saved;
        mbedtls_platform_zeroize(&candidate, sizeof(candidate));
        next = millis() + ((waitingForClock || interrupted) ? 1000 : 30000);
        portENTER_CRITICAL(&lock);
        working = false;
        portEXIT_CRITICAL(&lock);
        // Also detect link loss between periodic reachability checks.
        while (retry && WiFi.isConnected() && (healthy || int32_t(millis()-next)<0)) {
            serviceSetup();
            delay(setupHotspot() == Hotspot::Open ? 15 : 200);
            portENTER_CRITICAL(&lock);
            bool changed = pending || claim.sid[0] || scanPending;
            portEXIT_CRITICAL(&lock);
            if (changed) break;
        }
        if (connected && retry && !WiFi.isConnected()) { publish("link-lost"); next = millis()+2000; }
    }
}

bool startWifiWorker(const char *hotspotName, const char *hotspotPassword) {
    setupName = hotspotName;
    setupPassword = hotspotPassword;
    return xTaskCreate(wifiWorker, "tomato-wifi", WifiWorkerStackBytes, nullptr, 1, nullptr) == pdPASS;
}
