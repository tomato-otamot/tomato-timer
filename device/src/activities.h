#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

namespace Activities {
struct Activity {
  String id;
  String name;
  uint32_t seconds = 0;
};

enum class SaveResult { Saved, Conflict, Invalid, StorageUnavailable };

bool begin();
uint32_t generation();
Activity selected();
Activity selectNext();
void describe(JsonDocument &result);
SaveResult save(const String &expectedRevision, JsonArrayConst list);
void sync();
}
