#pragma once

#include <new>
#include <freertos/queue.h>
#include "activity_page.h"

namespace CydActivities {
constexpr size_t MaxActivities = 10;
constexpr size_t MaxNameBytes = 40;
constexpr uint32_t RetryInterval = 30000;
constexpr char ActivitiesKey[] = "activities";
constexpr char SyncedKey[] = "activitySync";

struct Activity {
  String id;
  String name;
  uint32_t seconds;
};

Activity items[MaxActivities] = {{"work", "Work", 1500}, {"arts", "Arts", 2400}, {"custom", "10-second test", 10}};
size_t count = 3;
size_t selected = 0;
String revision = "defaults-v1";
String syncedTag;
String cloudTag;
uint32_t nextSyncAttempt = 0;
Preferences *flash = nullptr;
QueueHandle_t syncResults = nullptr;
bool syncing = false;

struct SyncJob {
  String tag;
  String authUid;
  String url;
  String payload;
  String cachedToken;
  String refresh;
  CydCredentials renewed;
  String error;
  bool hasRenewed = false;
  int status = -1;
};

bool containsId(const Activity *list, size_t length, const String &id) {
  for (size_t i = 0; i < length; ++i) {
    if (list[i].id == id) return true;
  }
  return false;
}

bool validName(const String &name) {
  if (name.isEmpty() || name.length() > MaxNameBytes) return false;
  for (size_t i = 0; i < name.length(); ++i) {
    const auto value = static_cast<uint8_t>(name[i]);
    if (value < 0x20 || value == 0x7f) return false;
  }
  return true;
}

bool readList(JsonArrayConst array, Activity *result, bool editing) {
  if (array.isNull() || array.size() > MaxActivities) return false;
  size_t index = 0;
  for (JsonObjectConst item : array) {
    String id = item["id"] | "";
    String name = item["name"] | "";
    const uint32_t seconds = item["seconds"] | 0U;
    name.trim();
    if (!item["id"].is<const char *>() || !validName(name) ||
        !item["seconds"].is<uint32_t>() || seconds < MIN_FOCUS_SECONDS || seconds > MAX_FOCUS_SECONDS) {
      return false;
    }
    if (editing && id.isEmpty()) {
      do {
        id = randomHex(8);
      } while (containsId(items, count, id) || containsId(result, index, id));
    } else if (!safeDocumentId(id, 32) || containsId(result, index, id) ||
               (editing && !containsId(items, count, id))) {
      return false;
    }
    result[index++] = {id, name, seconds};
  }
  return index == array.size();
}

void replaceList(const Activity *list, size_t length, const String &newRevision) {
  const String selectedId = count ? items[selected].id : String();
  selected = 0;
  for (size_t i = 0; i < MaxActivities; ++i) {
    items[i] = i < length ? list[i] : Activity{};
    if (i < length && items[i].id == selectedId) selected = i;
  }
  count = length;
  revision = newRevision;
}

void writeList(JsonArray array, const Activity *list, size_t length) {
  for (size_t i = 0; i < length; ++i) {
    JsonObject item = array.add<JsonObject>();
    item["id"] = list[i].id;
    item["name"] = list[i].name;
    item["seconds"] = list[i].seconds;
  }
}

void load(Preferences &storage) {
  flash = &storage;
  if (flash->isKey(SyncedKey)) syncedTag = flash->getString(SyncedKey);
  if (!flash->isKey(ActivitiesKey)) return;
  JsonDocument saved;
  const String raw = flash->getString(ActivitiesKey);
  if (deserializeJson(saved, raw)) return;
  const String savedRevision = saved["revision"] | "";
  const JsonArrayConst list = saved["activities"].as<JsonArrayConst>();
  Activity restored[MaxActivities];
  if (safeDocumentId(savedRevision, 32) && readList(list, restored, false)) {
    replaceList(restored, list.size(), savedRevision);
  }
}

void setCloudOwner(const String &authUid) {
  cloudTag = authUid.isEmpty() || currentUid.isEmpty()
      ? String() : String(FIREBASE_PROJECT_ID) + "/" + currentUid + "/" + authUid + "/";
  nextSyncAttempt = millis();
}

bool synced() {
  return !cloudTag.isEmpty() && syncedTag == cloudTag + revision;
}

void sendList() {
  JsonDocument result;
  result["revision"] = revision;
  result["maxActivities"] = MaxActivities;
  result["maxNameBytes"] = MaxNameBytes;
  result["minSeconds"] = MIN_FOCUS_SECONDS;
  result["maxSeconds"] = MAX_FOCUS_SECONDS;
  result["synced"] = synced();
  writeList(result["activities"].to<JsonArray>(), items, count);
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
  if (currentUid.isEmpty()) {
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
  if ((request["revision"] | String()) != revision) {
    sendError(409, "LIST_CHANGED", "The device has a newer list. Reload from the device and try again.");
    return;
  }
  const JsonArrayConst list = request["activities"].as<JsonArrayConst>();
  Activity updated[MaxActivities];
  if (!readList(list, updated, true)) {
    sendError(400, "INVALID_ACTIVITIES", "Check the names, durations, and number of activities.");
    return;
  }

  JsonDocument saved;
  String newRevision;
  do {
    newRevision = randomHex(8);
  } while (newRevision == revision);
  saved["revision"] = newRevision;
  writeList(saved["activities"].to<JsonArray>(), updated, list.size());
  String serialized;
  serializeJson(saved, serialized);
  if (saved.overflowed() || serialized.isEmpty() || !flash ||
      flash->putString(ActivitiesKey, serialized) != serialized.length()) {
    sendError(503, "STORAGE_UNAVAILABLE", "The board could not save the activity list to flash.");
    return;
  }
  replaceList(updated, list.size(), newRevision);
  nextSyncAttempt = millis();
  sendList();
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
    bytes = server.readActivityBody(body, sizeof(body), acceptsBody && !currentUid.isEmpty());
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

void runSync(void *argument) {
  auto *job = static_cast<SyncJob *>(argument);
  if (job->cachedToken.isEmpty()) {
    job->hasRenewed = fetchCydCredentials(job->refresh, job->authUid, job->renewed);
  }
  const String &token = job->hasRenewed ? job->renewed.token : job->cachedToken;
  if (!token.isEmpty()) {
    String response;
    job->status = googleRequest(job->url, "PATCH", job->payload, token, response);
    if (job->status > 0 && job->status != 200) {
      job->error = googleError(response, "No error message from Firestore.");
    }
  }
  xQueueSend(syncResults, &job, portMAX_DELAY);
  vTaskDelete(nullptr);
}

bool syncRunning() {
  return syncing;
}

void finishSync() {
  SyncJob *job = nullptr;
  if (!syncing || xQueueReceive(syncResults, &job, 0) != pdTRUE) return;
  if (job->tag.startsWith(cloudTag) && !cloudTag.isEmpty()) {
    if (job->hasRenewed) applyCydCredentials(job->renewed);
    if (job->status == 200) {
      syncedTag = job->tag;
      if (flash) flash->putString(SyncedKey, syncedTag);
      Serial.println("Activity list copied to Firestore.");
    } else {
      if (job->status == 401) currentIdToken = "";
      Serial.println("Activity sync pending. Firestore status: " + String(job->status));
      if (!job->error.isEmpty()) Serial.println(job->error);
    }
  }
  delete job;
  syncing = false;
}

void sync(const String &authUid, const String &refresh) {
  if (syncing || !syncResults || synced() || cloudTag.isEmpty() ||
      static_cast<int32_t>(millis() - nextSyncAttempt) < 0) return;

  nextSyncAttempt = millis() + RetryInterval;
  auto *job = new (std::nothrow) SyncJob;
  if (!job) return;
  JsonDocument document;
  JsonObject fields = document["fields"].to<JsonObject>();
  fields["deviceId"]["stringValue"] = deviceId;
  fields["revision"]["stringValue"] = revision;
  JsonArray array = fields["activities"]["arrayValue"]["values"].to<JsonArray>();
  for (size_t i = 0; i < count; ++i) {
    JsonObject item = array.add<JsonObject>()["mapValue"]["fields"].to<JsonObject>();
    item["id"]["stringValue"] = items[i].id;
    item["name"]["stringValue"] = items[i].name;
    item["seconds"]["integerValue"] = String(items[i].seconds);
  }
  serializeJson(document, job->payload);
  if (document.overflowed() || job->payload.isEmpty()) {
    delete job;
    return;
  }
  job->tag = cloudTag + revision;
  job->url = firestoreDocumentsUrl() + "users/" + currentUid + "/devices/" +
             authUid + "/settings/activities";
  job->authUid = authUid;
  job->refresh = refresh;
  if (hasCydToken()) job->cachedToken = currentIdToken;
  syncing = xTaskCreate(runSync, "activitySync", 8192, job, 1, nullptr) == pdPASS;
  if (!syncing) delete job;
}
}

void beginActivityEditor() {
  CydActivities::syncResults = xQueueCreate(1, sizeof(CydActivities::SyncJob *));
  const char *headers[] = {"Origin", "Content-Type"};
  server.collectHeaders(headers, 2);
  server.on("/", HTTP_GET, []() {
    if (!CydActivities::allowLocalEditor()) return;
    server.sendHeader("Cache-Control", "no-store");
    server.sendHeader("X-Content-Type-Options", "nosniff");
    server.send_P(200, "text/html; charset=utf-8", ACTIVITY_PAGE_HTML);
  });
  server.on("/api/activities", HTTP_GET, []() {
    if (CydActivities::allowLocalEditor()) CydActivities::sendList();
  });
  server.addHandler(new CydActivities::SaveActivityRequest);
  server.begin();
}
