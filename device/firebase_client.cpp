#include "firebase_client.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_system.h>

#include "config.h"
#include "google_roots.h"

namespace Firebase {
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

// Returns an HTTP status code, or a negative transport error. No secrets are logged.
int request(const String &url, const char *method, const String &body,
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

String errorMessage(const String &response, const String &fallback) {
  JsonDocument error;
  if (!deserializeJson(error, response) && error["error"]["message"].is<const char *>()) {
    String message = error["error"]["message"].as<String>();
    return message.substring(0, 300);
  }
  return fallback;
}

String documentsUrl() {
  return "https://firestore.googleapis.com/v1/projects/" + String(FIREBASE_PROJECT_ID) +
         "/databases/(default)/documents/";
}
}
