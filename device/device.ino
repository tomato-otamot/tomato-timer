/* Tomato Timer firmware for the ESP32 CYD. */

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <WiFiManager.h>
#include <ArduinoJson.h>
#include <esp_system.h>
#include <time.h>
#include "config.h"
#include "google_roots.h"
// The Arduino ESP32 2.x raw handler runs before WebServer buffers a POST.
class ActivityWebServer : public WebServer {
 public:
  using WebServer::WebServer;

  int readActivityBody(char *buffer, size_t capacity, bool accept) {
    const int length = _clientContentLength;
    _clientContentLength = 0;  // The handler consumes the body instead of the generic parser.
    if (!accept) return 0;
    if (length <= 0) return -1;
    if (static_cast<size_t>(length) >= capacity) return -2;
    const uint32_t started = millis();
    int received = 0;
    while (received < length && millis() - started < 500) {
      const int available = _currentClient.available();
      if (available <= 0) {
        if (!_currentClient.connected()) return -1;
        delay(1);
        continue;
      }
      const int count = _currentClient.read(reinterpret_cast<uint8_t *>(buffer + received),
                                            min(available, length - received));
      if (count > 0) received += count;
    }
    if (received != length) return -1;
    buffer[received] = '\0';
    return received;
  }
};

static_assert(sizeof(SETUP_WIFI_PASSWORD) >= 9 && sizeof(SETUP_WIFI_PASSWORD) <= 64,
              "The Wi-Fi setup password must be 8 to 63 bytes long.");

ActivityWebServer server(80);
String deviceId;
String setupSsid;
String currentUid;
String currentIdToken;
String lastUploadError;

struct FocusRecord {
  String sessionId;
  String ownerUid;
  String activityId;
  String label;
  time_t startedAt = 0;
  time_t endedAt = 0;
  uint32_t startedMillis = 0;
  uint32_t plannedSeconds = 0;
  uint32_t actualSeconds = 0;
  String outcome;
};

FocusRecord activeFocus;
FocusRecord pendingFocus;
bool hasActive = false;
bool hasPending = false;

String randomHex(size_t bytes) {
  static const char hex[] = "0123456789abcdef";
  String output;
  output.reserve(bytes * 2);
  for (size_t i = 0; i < bytes; ++i) {
    uint8_t byteValue = (uint8_t)esp_random();
    output += hex[byteValue >> 4];
    output += hex[byteValue & 15];
  }
  return output;
}

bool clockReady() {
  return time(nullptr) >= 1704067200;  // 2024-01-01 UTC; NTP must set the clock.
}

String isoTimestamp(time_t timestamp) {
  struct tm utc;
  gmtime_r(&timestamp, &utc);
  char buffer[25];
  strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &utc);
  return String(buffer);
}

bool configured() {
  return !String(FIREBASE_API_KEY).startsWith("YOUR_") &&
         !String(FIREBASE_PROJECT_ID).startsWith("YOUR_") &&
         !String(FIREBASE_AUTH_DOMAIN).startsWith("YOUR_");
}

bool safeDocumentId(const String &value, size_t maximum) {
  if (value.isEmpty() || value.length() > maximum) return false;
  for (size_t i = 0; i < value.length(); ++i) {
    char c = value[i];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
          (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
  }
  return true;
}

void sendJson(int status, JsonDocument &body) {
  String serialized;
  serializeJson(body, serialized);
  server.sendHeader("Cache-Control", "no-store");
  server.sendHeader("X-Content-Type-Options", "nosniff");
  server.send(status, "application/json", serialized);
}

void sendError(int status, const char *code, const String &message) {
  JsonDocument body;
  body["ok"] = false;
  body["code"] = code;
  body["error"] = message;
  sendJson(status, body);
}

// Returns an HTTP status code, or a negative transport error. No secrets are logged.
int googleRequestWithType(const String &url, const char *method, const String &body,
                          const String &idToken, String &response, const char *contentType) {
  if (WiFi.status() != WL_CONNECTED) {
    response = "Wi-Fi is not connected.";
    return -1;
  }
  if (!clockReady()) {
    response = "Waiting for internet time synchronization.";
    return -2;
  }
  WiFiClientSecure tls;
  tls.setCACert(GOOGLE_ROOT_CA);
  HTTPClient http;
  http.setConnectTimeout(8000);
  http.setTimeout(12000);
  if (!http.begin(tls, url)) {
    response = "Could not start the HTTPS connection.";
    return -3;
  }
  http.addHeader("Content-Type", contentType);
  if (!idToken.isEmpty()) http.addHeader("Authorization", "Bearer " + idToken);
  int status = http.sendRequest(method, body);
  response = status > 0 ? http.getString() : HTTPClient::errorToString(status);
  http.end();
  return status;
}

int googleRequest(const String &url, const char *method, const String &body,
                  const String &idToken, String &response) {
  return googleRequestWithType(url, method, body, idToken, response, "application/json");
}

String googleError(const String &response, const String &fallback) {
  JsonDocument error;
  if (!deserializeJson(error, response) && error["error"]["message"].is<const char *>()) {
    String message = error["error"]["message"].as<String>();
    return message.substring(0, 300);
  }
  return fallback;
}

String firestoreDocumentsUrl() {
  return "https://firestore.googleapis.com/v1/projects/" + String(FIREBASE_PROJECT_ID) +
         "/databases/(default)/documents/";
}

void beginFocus(const String &activityId, const String &label, uint32_t planned) {
  activeFocus = FocusRecord();
  activeFocus.sessionId = randomHex(16);
  activeFocus.ownerUid = currentUid;
  activeFocus.activityId = activityId;
  activeFocus.label = label;
  activeFocus.plannedSeconds = planned;
  activeFocus.startedAt = time(nullptr);
  activeFocus.startedMillis = millis();
  hasActive = true;
  lastUploadError = "";
}

bool ensureCydToken();
String describeCydSessionDenial(const String &writeResponse);
void storeCydPending();
void clearCydPending();

// Returns 200 on a confirmed write. A failed write retains the exact same record.
int uploadPending() {
  if (!hasPending) return 200;
  if (!ensureCydToken()) return 503;
  if (currentIdToken.isEmpty() || currentUid != pendingFocus.ownerUid) {
    lastUploadError = "Sign in as the session owner, then retry the upload.";
    return 401;
  }
  JsonDocument document;
  JsonObject fields = document["fields"].to<JsonObject>();
  fields["deviceId"]["stringValue"] = deviceId;
  fields["activityId"]["stringValue"] = pendingFocus.activityId;
  fields["activityNameAtStart"]["stringValue"] = pendingFocus.label;
  fields["startedAt"]["timestampValue"] = isoTimestamp(pendingFocus.startedAt);
  fields["endedAt"]["timestampValue"] = isoTimestamp(pendingFocus.endedAt);
  fields["actualFocusSeconds"]["integerValue"] = String(pendingFocus.actualSeconds);
  fields["plannedFocusSeconds"]["integerValue"] = String(pendingFocus.plannedSeconds);
  fields["outcome"]["stringValue"] = pendingFocus.outcome;
  String body;
  serializeJson(document, body);
  String url = firestoreDocumentsUrl() + "users/" + pendingFocus.ownerUid +
               "/sessions/" + pendingFocus.sessionId;
  String response;
  int status = googleRequest(url, "PATCH", body, currentIdToken, response);
  if (status == 200) {
    clearCydPending();
    Serial.println("Session saved to Firestore: " + pendingFocus.sessionId);
    hasPending = false;
    pendingFocus = FocusRecord();
    lastUploadError = "";
    return 200;
  }
  if (status == 401) {
    currentIdToken = "";
    lastUploadError = "The Firebase token expired or was rejected. The device will renew it on retry.";
    return 401;
  }
  if (status == 403) {
    lastUploadError = describeCydSessionDenial(response);
    return 403;
  }
  lastUploadError = status <= 0
      ? "Upload failed: " + response
      : "Firestore HTTP " + String(status) + ": " + googleError(response, "Could not save the session.");
  return status <= 0 ? 503 : 502;
}

void finishFocus(bool automatic) {
  if (!hasActive) return;
  pendingFocus = activeFocus;
  uint32_t elapsed = (uint32_t)(millis() - activeFocus.startedMillis) / 1000;
  pendingFocus.actualSeconds = automatic ? activeFocus.plannedSeconds
      : (elapsed < activeFocus.plannedSeconds ? elapsed : activeFocus.plannedSeconds);
  pendingFocus.endedAt = activeFocus.startedAt + pendingFocus.actualSeconds;
  pendingFocus.outcome = pendingFocus.actualSeconds >= activeFocus.plannedSeconds
      ? "completed" : "stopped";
  hasPending = true;
  hasActive = false;
  activeFocus = FocusRecord();
  storeCydPending();
}

#include "CYDStandalone.h"

void setup() {
  Serial.begin(115200);
  WiFi.mode(WIFI_STA);
  uint64_t chip = ESP.getEfuseMac();
  char id[24];
  snprintf(id, sizeof(id), "esp32-%012llx", (unsigned long long)chip);
  deviceId = id;
  setupSsid = "Pomodoro-Setup-" + deviceId.substring(deviceId.length() - 6);
  beginCyd();

  WiFiManager manager;
  manager.setDebugOutput(false);
  manager.setConnectTimeout(20);
  manager.setConfigPortalTimeout(0);
  manager.setAPCallback([](WiFiManager *) {
    const IPAddress portalIp = WiFi.softAPIP();
    if (portalIp == IPAddress(0, 0, 0, 0)) {
      Serial.println("The Wi-Fi setup hotspot has no IP address.");
      return;
    }
    Serial.println("Join setup hotspot: " + setupSsid);
    Serial.println("Setup hotspot password: see CYD_SETUP_WIFI_PASSWORD in config.local.h");
    Serial.println("Open http://" + portalIp.toString() + "/ to configure Wi-Fi.");
    showCydWifiSetup(portalIp);
  });
  Serial.println("Trying saved Wi-Fi settings...");
  while (!manager.autoConnect(setupSsid.c_str(), SETUP_WIFI_PASSWORD)) {
    Serial.println("Wi-Fi setup ended before connecting. Trying again in 5 seconds.");
    delay(5000);
  }
  WiFi.setAutoReconnect(true);
  configTime(0, 0, "time.google.com", "pool.ntp.org");
  loadCydState();
  beginActivityEditor();
}

void loop() {
  runCyd();
  if (hasActive && (uint32_t)(millis() - activeFocus.startedMillis) / 1000 >= activeFocus.plannedSeconds) {
    finishFocus(true);
  }
  delay(2);
}
