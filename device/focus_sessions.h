#pragma once

#include <Arduino.h>

class Preferences;

namespace FocusSessions {
struct Status {
  bool active = false;
  bool pending = false;
  bool retryRequested = false;
  bool uploading = false;
  int uploadResult = 0;
  String uploadError;
};

const Status &status();
const String &activeLabel();
uint32_t remainingSeconds();

void restore(Preferences &storage);
void start(const String &activityId, const String &label, uint32_t planned);
void finish();
void tick();
bool requestRetry();
bool uploadIfDue(uint32_t now, void (*showProgress)());
}
