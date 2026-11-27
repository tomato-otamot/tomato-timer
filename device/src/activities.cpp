#include "activities.h"

#include <Preferences.h>
#include <atomic>
#include <esp_random.h>
#include <freertos/semphr.h>

#include "cloud_pairing.h"
#include "device_link.h"

namespace Activities {
namespace {
constexpr uint32_t SecondsPerMinute = 60;
constexpr uint32_t MinSeconds = SecondsPerMinute;
constexpr uint32_t MaxSeconds = 99 * SecondsPerMinute;
constexpr uint32_t MaxAllGold = 10;
constexpr uint32_t SavedMinSeconds = 5;
constexpr uint32_t SavedMaxSeconds = 8 * 60 * 60;
constexpr uint32_t SavedMaxAllGold = 99;
std::atomic<uint32_t> changed{0};
SemaphoreHandle_t catalogLock;
String syncedRevision;
int32_t syncedEpoch = -1;
uint32_t nextSync;

struct CatalogGuard {
  CatalogGuard() { xSemaphoreTake(catalogLock, portMAX_DELAY); }
  ~CatalogGuard() { xSemaphoreGive(catalogLock); }
};

String randomHex(size_t bytes) {
  String value;
  value.reserve(bytes * 2);
  constexpr char digits[] = "0123456789abcdef";
  for (size_t i = 0; i < bytes; ++i) {
    const uint8_t byte = esp_random();
    value += digits[byte >> 4];
    value += digits[byte & 15];
  }
  return value;
}

bool safeDocumentId(const String &id, size_t maxLength) {
  if (id.isEmpty() || id.length() > maxLength) return false;
  for (const char *p = id.c_str(); *p; ++p) {
    if (!isalnum(static_cast<unsigned char>(*p)) && *p != '_' && *p != '-') return false;
  }
  return true;
}

constexpr size_t MaxActivities = 10;
constexpr size_t MaxNameBytes = 40;
constexpr char ActivitiesKey[] = "activities";

const Activity DefaultActivity{"default-focus", "Default", DefaultTomatoTime};
Activity items[MaxActivities] = {DefaultActivity};
size_t count = 1;
size_t selectedIndex = 0;
String revision = "defaults-v3";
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

bool readDuration(JsonVariantConst value, uint32_t &seconds, bool editing) {
  seconds = value | 0U;
  if (!value.is<uint32_t>()) return false;
  if (editing) {
    return seconds >= MinSeconds && seconds <= MaxSeconds && seconds % SecondsPerMinute == 0;
  }
  return seconds >= SavedMinSeconds && seconds <= SavedMaxSeconds;
}

bool readTiming(JsonObjectConst item, Activity &activity, bool editing) {
  const uint32_t maxAllGold = editing ? MaxAllGold : SavedMaxAllGold;
  activity.allGold = item["all_gold"] | 0U;
  return readDuration(item["tomato_time"], activity.tomatoTime, editing) &&
         readDuration(item["short_break"], activity.shortBreak, editing) &&
         item["all_gold"].is<uint32_t>() && activity.allGold >= 1 && activity.allGold <= maxAllGold &&
         readDuration(item["long_break"], activity.longBreak, editing);
}

bool readList(JsonArrayConst array, Activity *result, bool editing) {
  if (array.isNull() || array.size() > MaxActivities) return false;
  size_t index = 0;
  for (JsonObjectConst item : array) {
    String id = item["id"] | "";
    String name = item["name"] | "";
    Activity activity;
    name.trim();
    if (!item["id"].is<const char *>() || !validName(name) || !readTiming(item, activity, editing)) {
      return false;
    }
    if (editing && id.isEmpty()) {
      do {
        id = randomHex(8);
      } while (containsId(items, count, id) || containsId(result, index, id));
      if (id.length() != 16) return false;
    } else if (!safeDocumentId(id, 32) || containsId(result, index, id) ||
               (editing && !containsId(items, count, id))) {
      return false;
    }
    activity.id = id;
    activity.name = name;
    result[index++] = activity;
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
    item["tomato_time"] = list[i].tomatoTime;
    item["short_break"] = list[i].shortBreak;
    item["all_gold"] = list[i].allGold;
    item["long_break"] = list[i].longBreak;
  }
}


bool synced() {
  const int32_t epoch = devicePairingEpoch();
  return epoch >= 0 && syncedEpoch == epoch && syncedRevision == revision;
}
}

bool begin() {
  catalogLock = xSemaphoreCreateMutex();
  if (!catalogLock) return false;
  Preferences storage;
  if (storage.begin("focus-cyd") && storage.isKey(ActivitiesKey)) {
    JsonDocument saved;
    const String raw = storage.getString(ActivitiesKey);
    if (!deserializeJson(saved, raw, DeserializationOption::NestingLimit(5))) {
      const String savedRevision = saved["revision"] | "";
      Activity restored[MaxActivities];
      const auto list = saved["activities"].as<JsonArrayConst>();
      if (list.size() > 0 && safeDocumentId(savedRevision, 32) && readList(list, restored, false)) {
        replaceList(restored, list.size(), savedRevision);
      }
    }
  }
  nextSync = millis();
  return true;
}

uint32_t generation() { return changed.load(); }

Activity selected() {
  CatalogGuard guard;
  return count ? items[selectedIndex] : Activity{};
}

Activity selectAdjacent(bool forward) {
  CatalogGuard guard;
  if (!count) return {};
  selectedIndex = (selectedIndex + (forward ? 1 : count - 1)) % count;
  return items[selectedIndex];
}

void describe(JsonDocument &result) {
  CatalogGuard guard;
  result["revision"] = revision;
  result["maxActivities"] = MaxActivities;
  result["maxNameBytes"] = MaxNameBytes;
  result["minSeconds"] = MinSeconds;
  result["maxSeconds"] = MaxSeconds;
  result["maxAllGold"] = MaxAllGold;
  JsonObject defaults = result["defaults"].to<JsonObject>();
  defaults["tomato_time"] = DefaultTomatoTime;
  defaults["short_break"] = DefaultShortBreak;
  defaults["all_gold"] = DefaultAllGold;
  defaults["long_break"] = DefaultLongBreak;
  result["synced"] = synced();
  writeList(result["activities"].to<JsonArray>(), items, count);
}

SaveResult save(const String &expectedRevision, JsonArrayConst list) {
  if (expectedRevision != revision) return SaveResult::Conflict;
  Activity updated[MaxActivities];
  if (!readList(list, updated, true)) return SaveResult::Invalid;
  size_t length = list.size();
  if (length == 0) {
    updated[0] = DefaultActivity;
    length = 1;
  }
  const String newRevision = randomHex(8);
  if (newRevision.length() != 16 || newRevision == revision) return SaveResult::StorageUnavailable;

  JsonDocument document;
  document["revision"] = newRevision;
  writeList(document["activities"].to<JsonArray>(), updated, length);
  String serialized;
  serializeJson(document, serialized);
  Preferences storage;
  if (document.overflowed() || serialized.length() != measureJson(document) ||
      !storage.begin("focus-cyd") || storage.putString(ActivitiesKey, serialized) != serialized.length()) {
    return SaveResult::StorageUnavailable;
  }
  {
    CatalogGuard guard;
    replaceList(updated, length, newRevision);
    ++changed;
  }
  nextSync = millis();
  return SaveResult::Saved;
}

void sync() {
  const int32_t epoch = devicePairingEpoch();
  if (epoch < 0 || !deviceLinked() || static_cast<int32_t>(millis() - nextSync) < 0 || synced()) return;
  nextSync = millis() + 30000;

  JsonDocument document;
  document["revision"] = revision;
  writeList(document["activities"].to<JsonArray>(), items, count);
  String body;
  serializeJson(document, body);
  if (document.overflowed() || body.length() != measureJson(document)) return;
  const int result = uploadCloudActivities(epoch, body.c_str());
  if (result == 204) {
    syncedRevision = revision;
    syncedEpoch = epoch;
    Serial.println("Sauce Mode: activities synced to Firestore.");
  } else {
    Serial.printf("Sauce Mode: activity sync pending (%d).\n", result);
  }
}
}
