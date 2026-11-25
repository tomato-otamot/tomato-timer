#include "focus_sessions.h"

#include <Preferences.h>
#include <atomic>
#include <esp_random.h>
#include <freertos/semphr.h>

#include "cloud_pairing.h"
#include "device_link.h"
#include "pairing_format.h"

namespace FocusSessions {
namespace {
constexpr char Storage[] = "tomato-session";
constexpr char PendingKey[] = "pending";
constexpr uint32_t Version = 1;
constexpr uint32_t RetryInterval = 30000;

struct Record {
    uint32_t version = Version;
    int32_t epoch = -1;
    int64_t startedAt = 0;
    uint32_t planned = 0, actual = 0;
    char id[33]{}, activityId[33]{}, activityName[41]{};
};

Record pending;
SemaphoreHandle_t mutex;
std::atomic<Status> queueStatus{Status::Empty};
bool persisted;
uint32_t nextAttempt;

struct QueueGuard {
    QueueGuard() { xSemaphoreTake(mutex, portMAX_DELAY); }
    ~QueueGuard() { xSemaphoreGive(mutex); }
};

bool persist() {
    Preferences prefs;
    return prefs.begin(Storage) &&
           prefs.putBytes(PendingKey, &pending, sizeof(pending)) == sizeof(pending);
}

bool erase() {
    Preferences prefs;
    if (!prefs.begin(Storage) || (prefs.isKey(PendingKey) && !prefs.remove(PendingKey))) return false;
    pending = {};
    persisted = false;
    return true;
}

bool valid(const Record &record) {
    if (record.version != Version || record.epoch < 0 || record.startedAt < 1704067200 ||
        record.planned < 5 || record.planned > 28800 || record.actual > record.planned ||
        record.id[32] || record.activityId[32] || record.activityName[40] ||
        !record.activityId[0] || !record.activityName[0]) return false;
    for (size_t i = 0; i < 32; ++i) {
        const char c = record.id[i];
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'))) return false;
    }
    return true;
}

bool serializeRecord(const Record &record, String &payload) {
    JsonDocument document;
    document["sessionId"] = record.id;
    document["activityId"] = record.activityId;
    document["activityNameAtStart"] = record.activityName;
    document["startedAt"] = record.startedAt;
    document["plannedFocusSeconds"] = record.planned;
    document["actualFocusSeconds"] = record.actual;
    document["outcome"] = record.actual == record.planned ? "completed" : "stopped";
    serializeJson(document, payload);
    return !document.overflowed() && payload.length() == measureJson(document);
}

int upload(const Record &record) {
    String payload;
    // Release the JSON document's allocations before starting the TLS handshake.
    if (!serializeRecord(record, payload)) return 0;
    return uploadCloudFocusSession(record.epoch, payload.c_str());
}
}

bool begin() {
    mutex = xSemaphoreCreateMutex();
    if (!mutex) return false;
    Preferences prefs;
    if (prefs.begin(Storage) && prefs.isKey(PendingKey)) {
        if (prefs.getBytesLength(PendingKey) == sizeof(pending) &&
            prefs.getBytes(PendingKey, &pending, sizeof(pending)) == sizeof(pending) && valid(pending)) {
            persisted = true;
            queueStatus = Status::Pending;
        } else {
            pending = {};
            Serial.println("Tomato: could not restore the pending focus session.");
        }
    }
    nextAttempt = millis();
    return true;
}

Status status() { return queueStatus.load(); }
bool canStart(Status queue) { return queue == Status::Empty || queue == Status::Uploaded; }

void save(const Activities::Activity &activity, time_t startedAt, uint32_t actualSeconds, int32_t epoch) {
    QueueGuard guard;
    if (!canStart(status())) return;
    uint8_t entropy[16];
    esp_fill_random(entropy, sizeof(entropy));
    tomato::hex(entropy, pending.id);
    strlcpy(pending.activityId, activity.id.c_str(), sizeof(pending.activityId));
    strlcpy(pending.activityName, activity.name.c_str(), sizeof(pending.activityName));
    pending.startedAt = startedAt;
    pending.planned = activity.tomatoTime;
    pending.actual = actualSeconds;
    pending.epoch = epoch;
    persisted = persist();
    queueStatus = persisted ? Status::Pending : Status::MemoryOnly;
    nextAttempt = persisted ? millis() : millis() + RetryInterval;
    Serial.println(persisted ? "Tomato: focus session saved to flash." :
                              "Tomato: focus session is still in memory. Flash save failed.");
}

void service(bool networkReady) {
    if (canStart(status())) return;
    Record attempt;
    {
        QueueGuard guard;
        if (canStart(status())) return;
        const bool due = static_cast<int32_t>(millis() - nextAttempt) >= 0;
        if (status() == Status::Acknowledged) {
            if (due) {
                if (erase()) queueStatus = Status::Uploaded;
                else nextAttempt = millis() + RetryInterval;
            }
            return;
        }
        const int32_t epoch = devicePairingEpoch();
        if (epoch >= 0 && epoch != pending.epoch) {
            queueStatus = Status::Stale;
            return;
        }
        if (!due) return;
        if (!persisted) {
            persisted = persist();
            if (!persisted) {
                nextAttempt = millis() + RetryInterval;
                return;
            }
            queueStatus = Status::Pending;
        }
        if (status() == Status::Stale || !networkReady || !deviceLinked() || epoch < 0) return;
        attempt = pending;
        queueStatus = Status::Uploading;
    }

    const int result = upload(attempt);
    Serial.printf("Tomato Wi-Fi worker: minimum free stack=%u bytes\n",
                  unsigned(uxTaskGetStackHighWaterMark(nullptr)));
    QueueGuard guard;
    nextAttempt = millis() + RetryInterval;
    if (result == 204) {
        Serial.println("Tomato: focus session saved to Firestore.");
        queueStatus = erase() ? Status::Uploaded : Status::Acknowledged;
    } else {
        Serial.printf("Tomato: focus session still pending (%d).\n", result);
        queueStatus = Status::Failed;
    }
}

void retryNow() {
    QueueGuard guard;
    nextAttempt = millis();
}

void discardStale() {
    QueueGuard guard;
    const int32_t epoch = devicePairingEpoch();
    if (status() != Status::Stale || epoch < 0 || epoch == pending.epoch) return;
    if (!persisted || erase()) {
        pending = {};
        queueStatus = Status::Empty;
    }
}
}
