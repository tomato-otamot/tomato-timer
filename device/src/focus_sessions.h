#pragma once

#include <stdint.h>
#include <time.h>

#include "activities.h"

namespace FocusSessions {
bool begin();
bool full();
bool hasStale();
void save(const Activities::Activity &activity, time_t startedAt, uint32_t actualSeconds, int32_t epoch);
void timerStarted(time_t startedAt, uint32_t duration, int32_t epoch);
void timerStopped(int32_t epoch);
void service(bool networkReady);
void discardStale();
}
