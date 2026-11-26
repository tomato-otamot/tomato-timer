#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

namespace Activities {
constexpr uint32_t DefaultTomatoTime = 25 * 60;
constexpr uint32_t DefaultShortBreak = 5 * 60;
constexpr uint32_t DefaultAllGold = 4;
constexpr uint32_t DefaultLongBreak = 15 * 60;

struct Activity {
  String id;
  String name;
  uint32_t tomatoTime = 0;
  uint32_t shortBreak = DefaultShortBreak;
  uint32_t allGold = DefaultAllGold;
  uint32_t longBreak = DefaultLongBreak;
};

enum class SaveResult { Saved, Conflict, Invalid, StorageUnavailable };

bool begin();
uint32_t generation();
Activity selected();
Activity selectAdjacent(bool forward);
void describe(JsonDocument &result);
SaveResult save(const String &expectedRevision, JsonArrayConst list);
void sync();
}
