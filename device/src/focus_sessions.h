#pragma once

#include <stdint.h>
#include <time.h>

#include "activities.h"

namespace FocusSessions {
enum class Status { Empty, Pending, Uploading, Failed, MemoryOnly, Acknowledged, Uploaded, Stale };

bool begin();
Status status();
bool canStart(Status queue);
void save(const Activities::Activity &activity, time_t startedAt, uint32_t actualSeconds, int32_t epoch);
void service(bool networkReady);
void retryNow();
void discardStale();
}
