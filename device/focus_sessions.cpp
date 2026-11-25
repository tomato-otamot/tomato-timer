#include "focus_sessions.h"

#include <ArduinoJson.h>
#include <Preferences.h>

#include "config.h"
#include "device_auth.h"
#include "firebase_client.h"

namespace FocusSessions {
namespace {
constexpr uint32_t UploadRetryInterval = 30000UL;

Preferences *flash = nullptr;
Status state;
uint32_t lastUploadAttempt = 0;

struct FocusRecord {
  String sessionId;
  String ownerUid;
  String activityId;
  String label;
  time_t startedAt = 0;
  time_t endedAt = 0;
  uint32_t startedMillis = 0;
  uint32_t plannedSeconds = 0;
  uint32_t actualSeconds = 0;
  String outcome;
};

FocusRecord activeFocus;
FocusRecord pendingFocus;

String describeSessionDenial(const String &writeResponse) {
  static String diagnosedSession;
  static String diagnosis;
  if (diagnosedSession == pendingFocus.sessionId) return diagnosis;

  diagnosedSession = pendingFocus.sessionId;
  Serial.println("Session upload denied (HTTP 403): " +
                 Firebase::errorMessage(writeResponse, "No error message from Firestore."));
  DeviceAuth::logTokenClaims();
  String response;
  const int status = Firebase::request(DeviceAuth::bindingUrl(), "GET", "", DeviceAuth::idToken(), response);
  if (status == 404) {
    diagnosis = "Pairing record missing in Firestore.";
  } else if (status != 200) {
    diagnosis = "Could not verify pairing. Check Firebase.";
    Serial.println("Reading device pairing returned " + String(status) + ": " +
                   Firebase::errorMessage(response, "No error message from Firestore."));
  } else {
    JsonDocument binding;
    if (deserializeJson(binding, response)) {
      diagnosis = "Could not read the pairing record.";
    } else if ((binding["fields"]["ownerUid"]["stringValue"] | String()) != pendingFocus.ownerUid ||
               (binding["fields"]["deviceId"]["stringValue"] | String()) != DeviceAuth::deviceId()) {
      diagnosis = "Pairing details do not match this session.";
    } else {
      diagnosis = "Pairing matches. Check Firestore rules.";
    }
  }
  Serial.println(diagnosis);
  return diagnosis;
}

void storePending() {
  state.uploadResult = 0;
  lastUploadAttempt = millis() - UploadRetryInterval;
  JsonDocument record;
  record["project"] = FIREBASE_PROJECT_ID;
  record["owner"] = pendingFocus.ownerUid;
  record["id"] = pendingFocus.sessionId;
  record["activity"] = pendingFocus.activityId;
  record["label"] = pendingFocus.label;
  record["start"] = pendingFocus.startedAt;
  record["end"] = pendingFocus.endedAt;
  record["planned"] = pendingFocus.plannedSeconds;
  record["actual"] = pendingFocus.actualSeconds;
  record["outcome"] = pendingFocus.outcome;
  String saved;
  serializeJson(record, saved);
  if (!flash || flash->putString("pending", saved) != saved.length()) {
    state.uploadError = "This session is waiting in memory only.";
    Serial.println(state.uploadError);
  }
}

void clearPending() {
  if (flash && flash->isKey("pending") && !flash->remove("pending")) {
    Serial.println("Could not clear the saved queue. A retry uses the same document ID.");
  }
}


// Returns 200 on a confirmed write. A failed write retains the exact same record.
int uploadPending() {
  if (!DeviceAuth::ensureToken()) {
    state.uploadError = DeviceAuth::tokenError();
    return 503;
  }
  if (DeviceAuth::idToken().isEmpty() || DeviceAuth::ownerUid() != pendingFocus.ownerUid) {
    state.uploadError = "Sign in as the session owner, then retry the upload.";
    return 401;
  }
  JsonDocument document;
  JsonObject fields = document["fields"].to<JsonObject>();
  fields["deviceId"]["stringValue"] = DeviceAuth::deviceId();
  fields["activityId"]["stringValue"] = pendingFocus.activityId;
  fields["activityNameAtStart"]["stringValue"] = pendingFocus.label;
  fields["startedAt"]["timestampValue"] = Firebase::isoTimestamp(pendingFocus.startedAt);
  fields["endedAt"]["timestampValue"] = Firebase::isoTimestamp(pendingFocus.endedAt);
  fields["actualFocusSeconds"]["integerValue"] = String(pendingFocus.actualSeconds);
  fields["plannedFocusSeconds"]["integerValue"] = String(pendingFocus.plannedSeconds);
  fields["outcome"]["stringValue"] = pendingFocus.outcome;
  String body;
  serializeJson(document, body);
  String url = Firebase::documentsUrl() + "users/" + pendingFocus.ownerUid +
               "/sessions/" + pendingFocus.sessionId;
  String response;
  int status = Firebase::request(url, "PATCH", body, DeviceAuth::idToken(), response);
  if (status == 200) {
    clearPending();
    Serial.println("Session saved to Firestore: " + pendingFocus.sessionId);
    state.pending = false;
    pendingFocus = FocusRecord();
    state.uploadError = "";
    return 200;
  }
  if (status == 401) {
    DeviceAuth::clearToken();
    state.uploadError = "The Firebase token expired or was rejected. The device will renew it on retry.";
    return 401;
  }
  if (status == 403) {
    state.uploadError = describeSessionDenial(response);
    return 403;
  }
  state.uploadError = status <= 0
      ? "Upload failed: " + response
      : "Firestore HTTP " + String(status) + ": " + Firebase::errorMessage(response, "Could not save the session.");
  return status <= 0 ? 503 : 502;
}

}

const Status &status() { return state; }
const String &activeLabel() { return activeFocus.label; }

uint32_t remainingSeconds() {
  const uint32_t elapsed = (millis() - activeFocus.startedMillis) / 1000;
  return activeFocus.plannedSeconds - min(elapsed, activeFocus.plannedSeconds);
}

void restore(Preferences &storage) {
  flash = &storage;
  const String &owner = DeviceAuth::ownerUid();
  JsonDocument record;
  if (!owner.isEmpty() && storage.isKey("pending") &&
      !deserializeJson(record, storage.getString("pending")) &&
      (record["project"] | String()) == FIREBASE_PROJECT_ID && (record["owner"] | String()) == owner) {
    pendingFocus.ownerUid = owner;
    pendingFocus.sessionId = record["id"] | "";
    pendingFocus.activityId = record["activity"] | "";
    pendingFocus.label = record["label"] | "";
    pendingFocus.startedAt = record["start"] | 0LL;
    pendingFocus.endedAt = record["end"] | 0LL;
    pendingFocus.plannedSeconds = record["planned"] | 0U;
    pendingFocus.actualSeconds = record["actual"] | 0U;
    pendingFocus.outcome = record["outcome"] | "";
    state.pending = Firebase::safeDocumentId(pendingFocus.sessionId, 64) && Firebase::safeDocumentId(pendingFocus.activityId, 64);
  }
  lastUploadAttempt = millis() - UploadRetryInterval;
}

void start(const String &activityId, const String &label, uint32_t planned) {
  activeFocus = FocusRecord();
  activeFocus.sessionId = Firebase::randomHex(16);
  activeFocus.ownerUid = DeviceAuth::ownerUid();
  activeFocus.activityId = activityId;
  activeFocus.label = label;
  activeFocus.plannedSeconds = planned;
  activeFocus.startedAt = time(nullptr);
  activeFocus.startedMillis = millis();
  state.active = true;
  state.uploadError = "";
}

void finish() {
  pendingFocus = activeFocus;
  const uint32_t elapsed = (millis() - activeFocus.startedMillis) / 1000;
  pendingFocus.actualSeconds = min(elapsed, activeFocus.plannedSeconds);
  pendingFocus.endedAt = activeFocus.startedAt + pendingFocus.actualSeconds;
  pendingFocus.outcome = pendingFocus.actualSeconds >= activeFocus.plannedSeconds
      ? "completed" : "stopped";
  state.pending = true;
  state.active = false;
  activeFocus = FocusRecord();
  storePending();
}

void tick() {
  if (state.active && remainingSeconds() == 0) finish();
}

bool requestRetry() {
  if (state.retryRequested) return false;
  state.retryRequested = true;
  Serial.println("Session retry requested.");
  return true;
}

bool uploadIfDue(uint32_t now, void (*showProgress)()) {
  if (!state.pending || (!state.retryRequested && now - lastUploadAttempt < UploadRetryInterval)) {
    return false;
  }
  state.retryRequested = false;
  state.uploading = true;
  showProgress();
  Serial.println("Uploading pending session.");
  const int result = uploadPending();
  lastUploadAttempt = millis();
  state.uploading = false;
  state.uploadResult = result == 200 ? 0 : result;
  if (result != 200) Serial.println("Session remains pending. Upload result: " + String(result));
  return true;
}
}
