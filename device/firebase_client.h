#pragma once

#include <Arduino.h>
#include <time.h>

namespace Firebase {
bool clockReady();
String isoTimestamp(time_t timestamp);
bool configured();
bool safeDocumentId(const String &value, size_t maximum);
String randomHex(size_t bytes);

String documentsUrl();
int request(const String &url, const char *method, const String &body,
            const String &idToken, String &response, const char *contentType = "application/json");
String errorMessage(const String &response, const String &fallback);
}
