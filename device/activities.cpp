#include "activities.h"

#include <Preferences.h>
#include <freertos/queue.h>
#include <new>

#include "config.h"
#include "device_auth.h"
#include "firebase_client.h"

namespace Activities {
namespace {
constexpr size_t MaxActivities = 10;
constexpr size_t MaxNameBytes = 40;
constexpr uint32_t RetryInterval = 30000;
constexpr char ActivitiesKey[] = "activities";
constexpr char SyncedKey[] = "activitySync";

Activity items[MaxActivities] = {{"work", "Work", 1500}, {"arts", "Arts", 2400}, {"custom", "10-second test", 10}};
size_t count = 3;
size_t selectedIndex = 0;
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
  DeviceAuth::Credentials renewed;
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
        id = Firebase::randomHex(8);
      } while (containsId(items, count, id) || containsId(result, index, id));
    } else if (!Firebase::safeDocumentId(id, 32) || containsId(result, index, id) ||
               (editing && !containsId(items, count, id))) {
      return false;
    }
    result[index++] = {id, name, seconds};
  }
  return index == array.size();
}

void replaceList(const Activity *list, size_t length, const String &newRevision) {
  const String selectedId = count ? items[selectedIndex].id : String();
  selectedIndex = 0;
  for (size_t i = 0; i < MaxActivities; ++i) {
    items[i] = i < length ? list[i] : Activity{};
    if (i < length && items[i].id == selectedId) selectedIndex = i;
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

void runSync(void *argument) {
  auto *job = static_cast<SyncJob *>(argument);
  if (job->cachedToken.isEmpty()) {
    job->hasRenewed = DeviceAuth::refreshCredentials(job->refresh, job->authUid, job->renewed);
  }
  const String &token = job->hasRenewed ? job->renewed.token : job->cachedToken;
  if (!token.isEmpty()) {
    String response;
    job->status = Firebase::request(job->url, "PATCH", job->payload, token, response);
    if (job->status > 0 && job->status != 200) {
      job->error = Firebase::errorMessage(response, "No error message from Firestore.");
    }
  }
  xQueueSend(syncResults, &job, portMAX_DELAY);
  vTaskDelete(nullptr);
}
}

void begin() {
  syncResults = xQueueCreate(1, sizeof(SyncJob *));
}

const Activity *selected() {
  return count ? &items[selectedIndex] : nullptr;
}

void selectNext() {
  if (count) selectedIndex = (selectedIndex + 1) % count;
}

const String &listRevision() { return revision; }

void restore(Preferences &storage) {
  flash = &storage;
  if (flash->isKey(SyncedKey)) syncedTag = flash->getString(SyncedKey);
  if (!flash->isKey(ActivitiesKey)) return;
  JsonDocument saved;
  const String raw = flash->getString(ActivitiesKey);
  if (deserializeJson(saved, raw)) return;
  const String savedRevision = saved["revision"] | "";
  const JsonArrayConst list = saved["activities"].as<JsonArrayConst>();
  Activity restored[MaxActivities];
  if (Firebase::safeDocumentId(savedRevision, 32) && readList(list, restored, false)) {
    replaceList(restored, list.size(), savedRevision);
  }
}

void setCloudOwner() {
  const String &authUid = DeviceAuth::deviceUid();
  cloudTag = authUid.isEmpty() || DeviceAuth::ownerUid().isEmpty()
      ? String() : String(FIREBASE_PROJECT_ID) + "/" + DeviceAuth::ownerUid() + "/" + authUid + "/";
  nextSyncAttempt = millis();
}

bool synced() {
  return !cloudTag.isEmpty() && syncedTag == cloudTag + revision;
}

void describe(JsonDocument &result) {
  result["revision"] = revision;
  result["maxActivities"] = MaxActivities;
  result["maxNameBytes"] = MaxNameBytes;
  result["minSeconds"] = MIN_FOCUS_SECONDS;
  result["maxSeconds"] = MAX_FOCUS_SECONDS;
  result["synced"] = synced();
  writeList(result["activities"].to<JsonArray>(), items, count);
}

SaveResult save(const String &expectedRevision, JsonArrayConst list) {
  if (expectedRevision != revision) return SaveResult::Conflict;
  Activity updated[MaxActivities];
  if (!readList(list, updated, true)) return SaveResult::Invalid;

  JsonDocument saved;
  String newRevision;
  do {
    newRevision = Firebase::randomHex(8);
  } while (newRevision == revision);
  saved["revision"] = newRevision;
  writeList(saved["activities"].to<JsonArray>(), updated, list.size());
  String serialized;
  serializeJson(saved, serialized);
  if (saved.overflowed() || serialized.isEmpty() || !flash ||
      flash->putString(ActivitiesKey, serialized) != serialized.length()) {
    return SaveResult::StorageUnavailable;
  }
  replaceList(updated, list.size(), newRevision);
  nextSyncAttempt = millis();
  return SaveResult::Saved;
}

bool syncRunning() {
  return syncing;
}

void finishSync() {
  SyncJob *job = nullptr;
  if (!syncing || xQueueReceive(syncResults, &job, 0) != pdTRUE) return;
  if (job->tag.startsWith(cloudTag) && !cloudTag.isEmpty()) {
    if (job->hasRenewed) DeviceAuth::applyCredentials(job->renewed);
    if (job->status == 200) {
      syncedTag = job->tag;
      if (flash) flash->putString(SyncedKey, syncedTag);
      Serial.println("Activity list copied to Firestore.");
    } else {
      if (job->status == 401) DeviceAuth::clearToken();
      Serial.println("Activity sync pending. Firestore status: " + String(job->status));
      if (!job->error.isEmpty()) Serial.println(job->error);
    }
  }
  delete job;
  syncing = false;
}

void sync() {
  if (syncing || !syncResults || synced() || cloudTag.isEmpty() ||
      static_cast<int32_t>(millis() - nextSyncAttempt) < 0) return;

  nextSyncAttempt = millis() + RetryInterval;
  auto *job = new (std::nothrow) SyncJob;
  if (!job) return;
  JsonDocument document;
  JsonObject fields = document["fields"].to<JsonObject>();
  fields["deviceId"]["stringValue"] = DeviceAuth::deviceId();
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
  job->url = Firebase::documentsUrl() + "users/" + DeviceAuth::ownerUid() + "/devices/" +
             DeviceAuth::deviceUid() + "/settings/activities";
  job->authUid = DeviceAuth::deviceUid();
  job->refresh = DeviceAuth::refreshToken();
  if (DeviceAuth::tokenIsCurrent()) job->cachedToken = DeviceAuth::idToken();
  syncing = xTaskCreate(runSync, "activitySync", 8192, job, 1, nullptr) == pdPASS;
  if (!syncing) delete job;
}
}
