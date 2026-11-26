#include "activity_editor.h"

#include <ArduinoJson.h>
#include <WebServer.h>
#include <WiFi.h>
#include <memory>

#include "activities.h"
#include "device_link.h"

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

std::unique_ptr<ActivityWebServer> listener;
IPAddress listeningAddress;

void sendJson(int status, JsonDocument &body) {
  String serialized;
  serializeJson(body, serialized);
  listener->sendHeader("Cache-Control", "no-store");
  listener->sendHeader("X-Content-Type-Options", "nosniff");
  listener->send(status, "application/json", serialized);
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
  const String host = listener->hostHeader();
  const uint32_t subnet = WiFi.subnetMask();
  const uint32_t remote = listener->client().remoteIP();
  if (WiFi.status() != WL_CONNECTED ||
      (remote & subnet) != (static_cast<uint32_t>(address) & subnet) ||
      (host != ip && host != ip + ":80")) {
    sendError(403, "LOCAL_ADDRESS_REQUIRED", "Open the recipe editor using the address on the CYD screen.");
    return false;
  }
  if (!deviceLinked()) {
    sendError(403, "PAIR_FIRST", "Pair the CYD from its touchscreen before editing recipes.");
    return false;
  }
  return true;
}

void saveList(const char *body) {
  JsonDocument request;
  if (deserializeJson(request, body, DeserializationOption::NestingLimit(5))) {
    sendError(400, "INVALID_JSON", "Could not read the recipe list.");
    return;
  }

  using Activities::SaveResult;
  switch (Activities::save(request["revision"] | String(), request["activities"].as<JsonArrayConst>())) {
    case SaveResult::Saved:
      sendList();
      break;
    case SaveResult::Conflict:
      sendError(409, "LIST_CHANGED", "The CYD has a newer recipe list. Reload from the device and try again.");
      break;
    case SaveResult::Invalid:
      sendError(400, "INVALID_ACTIVITIES", "Check the recipe names, durations, and tomatoes per All Gold.");
      break;
    case SaveResult::StorageUnavailable:
      sendError(503, "STORAGE_UNAVAILABLE", "The CYD could not save the recipe list.");
      break;
  }
}

class SaveActivityRequest : public RequestHandler {
 public:
  bool canHandle(WebServer &, HTTPMethod method, const String &uri) override {
    return method == HTTP_POST && uri == "/api/activities";
  }

  bool canRaw(WebServer &, const String &uri) override {
    return uri == "/api/activities";
  }

  void raw(WebServer &, const String &, HTTPRaw &raw) override {
    if (raw.status != RAW_START) return;
    const String origin = listener->header("Origin");
    const bool sameOrigin = origin.isEmpty() || origin == "http://" + WiFi.localIP().toString();
    acceptsBody = sameOrigin && listener->header("Content-Type") == "application/json";
    bytes = listener->readActivityBody(body, sizeof(body), acceptsBody && deviceLinked());
  }

  bool handle(WebServer &, HTTPMethod, const String &) override {
    const bool received = acceptsBody;
    const int length = bytes;
    acceptsBody = false;
    bytes = 0;
    if (!allowLocalEditor()) return true;
    const String origin = listener->header("Origin");
    if (!origin.isEmpty() && origin != "http://" + WiFi.localIP().toString()) {
      sendError(403, "ORIGIN_NOT_ALLOWED", "Open the recipe editor using the address on the CYD screen.");
    } else if (!received) {
      sendError(415, "JSON_REQUIRED", "Send the recipe list as JSON.");
    } else if (length == -2) {
      sendError(413, "LIST_TOO_LARGE", "The recipe list is too large.");
    } else if (length <= 0) {
      sendError(400, "INCOMPLETE_BODY", "The CYD did not receive the complete recipe list. Try saving again.");
    } else {
      saveList(body);
    }
    return true;
  }

 private:
  bool acceptsBody = false;
  int bytes = 0;
  char body[2305];
};
}

void stop() {
  if (!listener) return;
  listener->stop();
  listener.reset();
  listeningAddress = IPAddress();
}

static void begin(const IPAddress &address) {
  listener.reset(new (std::nothrow) ActivityWebServer(address, 80));
  if (!listener) return;
  listeningAddress = address;
  const char *headers[] = {"Origin", "Content-Type"};
  listener->collectHeaders(headers, 2);
  listener->on("/", HTTP_GET, []() {
    if (!allowLocalEditor()) return;
    listener->sendHeader("Cache-Control", "no-store");
    listener->sendHeader("X-Content-Type-Options", "nosniff");
    listener->send_P(200, "text/html; charset=utf-8", activityPageStart, activityPageEnd - activityPageStart);
  });
  listener->on("/api/activities", HTTP_GET, []() {
    if (allowLocalEditor()) sendList();
  });
  auto *save = new (std::nothrow) SaveActivityRequest;
  if (!save) {
    stop();
    return;
  }
  listener->addHandler(save);
  listener->begin();
}

void poll() {
  if (!deviceLinked() || WiFi.status() != WL_CONNECTED || !WiFi.localIP()) {
    stop();
    return;
  }
  const auto address = WiFi.localIP();
  if (!listener || listeningAddress != address) {
    stop();
    begin(address);
  }
  if (listener) listener->handleClient();
}
}
