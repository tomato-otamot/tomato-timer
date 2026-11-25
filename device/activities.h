#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

class Preferences;

namespace Activities {
struct Activity {
  String id;
  String name;
  uint32_t seconds;
};

enum class SaveResult { Saved, Conflict, Invalid, StorageUnavailable };

void begin();
void restore(Preferences &storage);
const Activity *selected();
void selectNext();
const String &listRevision();
void describe(JsonDocument &result);
SaveResult save(const String &expectedRevision, JsonArrayConst list);

void setCloudOwner();
bool synced();
bool syncRunning();
void finishSync();
void sync();
}
