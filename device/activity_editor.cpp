#include "activity_editor.h"

#include <ArduinoJson.h>
#include <WebServer.h>
#include <WiFi.h>

#include "activities.h"
#include "device_auth.h"

extern const char activityPageStart[] asm("_binary_device_web_activities_html_start");
extern const char activityPageEnd[] asm("_binary_device_web_activities_html_end");

namespace ActivityEditor {
namespace {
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

ActivityWebServer server(80);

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

void sendList() {
  JsonDocument result;
  Activities::describe(result);
  sendJson(200, result);
}

bool allowLocalEditor() {
  const IPAddress address = WiFi.localIP();
  const String ip = address.toString();
  const String host = server.hostHeader();
  const uint32_t subnet = WiFi.subnetMask();
  const uint32_t remote = server.client().remoteIP();
  if (WiFi.status() != WL_CONNECTED ||
      (remote & subnet) != (static_cast<uint32_t>(address) & subnet) ||
      (host != ip && host != ip + ":80")) {
    sendError(403, "LOCAL_ADDRESS_REQUIRED", "Open the activity editor using the IP on the CYD screen.");
    return false;
  }
  if (DeviceAuth::ownerUid().isEmpty()) {
    sendError(403, "PAIR_FIRST", "Pair the CYD from its touchscreen before editing activities.");
    return false;
  }
  return true;
}

void saveList(const char *body) {
  JsonDocument request;
  if (deserializeJson(request, body, DeserializationOption::NestingLimit(5))) {
    sendError(400, "INVALID_JSON", "Could not read the activity list.");
    return;
  }

  using Activities::SaveResult;
  switch (Activities::save(request["revision"] | String(), request["activities"].as<JsonArrayConst>())) {
    case SaveResult::Saved:
      sendList();
      break;
    case SaveResult::Conflict:
      sendError(409, "LIST_CHANGED", "The device has a newer list. Reload from the device and try again.");
      break;
    case SaveResult::Invalid:
      sendError(400, "INVALID_ACTIVITIES", "Check the names, durations, and number of activities.");
      break;
    case SaveResult::StorageUnavailable:
      sendError(503, "STORAGE_UNAVAILABLE", "The board could not save the activity list to flash.");
      break;
  }
}

class SaveActivityRequest : public RequestHandler {
 public:
  bool canHandle(HTTPMethod method, String uri) override {
    return method == HTTP_POST && uri == "/api/activities";
  }

  bool canRaw(String uri) override {
    return uri == "/api/activities";
  }

  void raw(WebServer &, String, HTTPRaw &raw) override {
    if (raw.status != RAW_START) return;
    const String origin = server.header("Origin");
    const bool sameOrigin = origin.isEmpty() || origin == "http://" + WiFi.localIP().toString();
    acceptsBody = sameOrigin && server.header("Content-Type") == "application/json";
    bytes = server.readActivityBody(body, sizeof(body), acceptsBody && !DeviceAuth::ownerUid().isEmpty());
  }

  bool handle(WebServer &, HTTPMethod, String) override {
    const bool received = acceptsBody;
    const int length = bytes;
    acceptsBody = false;
    bytes = 0;
    if (!allowLocalEditor()) return true;
    const String origin = server.header("Origin");
    if (!origin.isEmpty() && origin != "http://" + WiFi.localIP().toString()) {
      sendError(403, "ORIGIN_NOT_ALLOWED", "Open the activity editor directly on the CYD.");
    } else if (!received) {
      sendError(415, "JSON_REQUIRED", "Send the activity list as JSON.");
    } else if (length == -2) {
      sendError(413, "LIST_TOO_LARGE", "The activity list is too large.");
    } else if (length <= 0) {
      sendError(400, "INCOMPLETE_BODY", "The complete activity list did not arrive.");
    } else {
      saveList(body);
    }
    return true;
  }

 private:
  bool acceptsBody = false;
  int bytes = 0;
  char body[2049];
};
}

void begin() {
  const char *headers[] = {"Origin", "Content-Type"};
  server.collectHeaders(headers, 2);
  server.on("/", HTTP_GET, []() {
    if (!allowLocalEditor()) return;
    server.sendHeader("Cache-Control", "no-store");
    server.sendHeader("X-Content-Type-Options", "nosniff");
    server.send_P(200, "text/html; charset=utf-8", activityPageStart, activityPageEnd - activityPageStart);
  });
  server.on("/api/activities", HTTP_GET, []() {
    if (allowLocalEditor()) sendList();
  });
  server.addHandler(new SaveActivityRequest);
  server.begin();
}

void poll() {
  server.handleClient();
}
}
