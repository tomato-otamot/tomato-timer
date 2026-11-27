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
constexpr size_t SlotCount = 24;
static_assert(SlotCount <= 100, "Slot keys use two digits");
constexpr uint32_t Version = 1;
constexpr uint32_t RetryInterval = 30000;

struct Record {
    uint32_t version = Version;
    int32_t epoch = -1;
    int64_t startedAt = 0;
    uint32_t planned = 0, actual = 0;
    char id[33]{}, activityId[33]{}, activityName[41]{};
};

enum class SlotState { Empty, InMemory, Pending, Acknowledged };
struct Slot {
    Record record;
    uint32_t lastAttempt = 0;
    SlotState state = SlotState::Empty;
};

Slot slots[SlotCount];
SemaphoreHandle_t mutex;
std::atomic<size_t> usedSlots{0};
uint32_t lastNetworkFailure;
bool timerRunning;
bool timerDirty = true;
time_t timerStartedAt, timerEndsAt;
int32_t timerEpoch = -1;
uint32_t timerGeneration, timerLastAttempt;

struct QueueGuard {
    QueueGuard() { xSemaphoreTake(mutex, portMAX_DELAY); }
    ~QueueGuard() { xSemaphoreGive(mutex); }
};

const char *slotKey(size_t index, char (&key)[10]) {
    if (index == 0) return "pending"; // The original slot keeps its flash key and record format.
    snprintf(key, sizeof(key), "pending%02u", static_cast<unsigned>(index % 100));
    return key;
}

bool persist(size_t index) {
    char key[10];
    const Record &record = slots[index].record;
    Preferences prefs;
    return prefs.begin(Storage) &&
           prefs.putBytes(slotKey(index, key), &record, sizeof(record)) == sizeof(record);
}

bool erase(size_t index) {
    char buffer[10];
    const char *key = slotKey(index, buffer);
    Preferences prefs;
    if (!prefs.begin(Storage) || (prefs.isKey(key) && !prefs.remove(key))) return false;
    slots[index] = {};
    --usedSlots;
    return true;
}

bool stale(const Slot &slot, int32_t epoch) {
    return epoch >= 0 && (slot.state == SlotState::Pending || slot.state == SlotState::InMemory) &&
           slot.record.epoch != epoch;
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
    if (prefs.begin(Storage)) {
        for (size_t index = 0; index < SlotCount; ++index) {
            char buffer[10];
            const char *key = slotKey(index, buffer);
            if (!prefs.isKey(key)) continue;
            auto &slot = slots[index];
            if (prefs.getBytesLength(key) == sizeof(slot.record) &&
                prefs.getBytes(key, &slot.record, sizeof(slot.record)) == sizeof(slot.record) &&
                valid(slot.record)) {
                slot.state = SlotState::Pending;
                slot.lastAttempt = millis() - RetryInterval;
                ++usedSlots;
            } else {
                slot = {};
                Serial.printf("Sauce Mode: could not restore focus session slot %u.\n", unsigned(index));
            }
        }
    }
    lastNetworkFailure = millis() - RetryInterval;
    timerLastAttempt = millis() - RetryInterval;
    return true;
}

bool full() { return usedSlots.load() >= SlotCount; }

bool hasStale() {
    QueueGuard guard;
    const int32_t epoch = devicePairingEpoch();
    for (const auto &slot : slots) {
        if (stale(slot, epoch)) return true;
    }
    return false;
}

void save(const Activities::Activity &activity, time_t startedAt, uint32_t actualSeconds, int32_t epoch) {
    QueueGuard guard;
    size_t index = 0;
    while (index < SlotCount && slots[index].state != SlotState::Empty) ++index;
    if (index == SlotCount) {
        Serial.println("Sauce Mode: no space for another focus session.");
        return;
    }

    auto &slot = slots[index];
    auto &record = slot.record;
    uint8_t entropy[16];
    esp_fill_random(entropy, sizeof(entropy));
    tomato::hex(entropy, record.id);
    strlcpy(record.activityId, activity.id.c_str(), sizeof(record.activityId));
    strlcpy(record.activityName, activity.name.c_str(), sizeof(record.activityName));
    record.startedAt = startedAt;
    record.planned = activity.tomatoTime;
    record.actual = actualSeconds;
    record.epoch = epoch;
    const bool persisted = persist(index);
    slot.state = persisted ? SlotState::Pending : SlotState::InMemory;
    slot.lastAttempt = persisted ? millis() - RetryInterval : millis();
    ++usedSlots;
    Serial.println(persisted ? "Sauce Mode: focus session saved to flash." :
                              "Sauce Mode: focus session is still in memory. Flash save failed.");
}

void timerStarted(time_t startedAt, uint32_t duration, int32_t epoch) {
    QueueGuard guard;
    timerRunning = true;
    timerStartedAt = startedAt;
    timerEndsAt = startedAt + duration;
    timerEpoch = epoch;
    timerDirty = true;
    ++timerGeneration;
    timerLastAttempt = millis() - RetryInterval;
}

void timerStopped(int32_t epoch) {
    QueueGuard guard;
    timerRunning = false;
    timerStartedAt = timerEndsAt = 0;
    timerEpoch = epoch;
    timerDirty = true;
    ++timerGeneration;
    timerLastAttempt = millis() - RetryInterval;
}

void service(bool networkReady) {
    struct TimerAttempt {
        bool ready = false, running = false;
        time_t startedAt = 0, endsAt = 0;
        int32_t epoch = -1;
        uint32_t generation = 0;
    } timer;
    {
        QueueGuard guard;
        const int32_t currentEpoch = devicePairingEpoch();
        if (timerDirty && timerEpoch < 0 && currentEpoch >= 0) timerEpoch = currentEpoch;
        if (networkReady && timerDirty && timerEpoch == currentEpoch &&
            millis() - timerLastAttempt >= RetryInterval) {
            timer = {true, timerRunning, timerStartedAt, timerEndsAt, timerEpoch, timerGeneration};
            timerLastAttempt = millis();
        }
    }
    if (timer.ready) {
        JsonDocument document;
        document["state"] = timer.running ? "running" : "stopped";
        if (timer.running) {
            document["startedAt"] = timer.startedAt;
            document["endsAt"] = timer.endsAt;
        }
        String payload;
        serializeJson(document, payload);
        const int result = uploadCloudTimerState(timer.epoch, payload.c_str());
        QueueGuard guard;
        if (timer.generation == timerGeneration) {
            if (result == 204) {
                timerDirty = false;
            } else if (result == 400 && timerRunning && time(nullptr) >= timerEndsAt) {
                timerRunning = false;
                timerStartedAt = timerEndsAt = 0;
                ++timerGeneration;
                timerLastAttempt = millis() - RetryInterval;
            }
        }
    }
    if (usedSlots.load() == 0) return;
    const int32_t epoch = devicePairingEpoch();
    size_t candidate = SlotCount;
    Record attempt;
    {
        QueueGuard guard;
        const uint32_t now = millis();
        const bool canUpload = networkReady && deviceLinked() && epoch >= 0 &&
                               now - lastNetworkFailure >= RetryInterval;
        for (size_t index = 0; index < SlotCount; ++index) {
            auto &slot = slots[index];
            if (slot.state == SlotState::Empty || now - slot.lastAttempt < RetryInterval) continue;
            if (slot.state == SlotState::Acknowledged) {
                if (!erase(index)) slot.lastAttempt = millis();
                continue;
            }
            if (slot.state == SlotState::InMemory) {
                if (!persist(index)) {
                    slot.lastAttempt = millis();
                    continue;
                }
                slot.state = SlotState::Pending;
            }
            if (canUpload && slot.record.epoch == epoch &&
                (candidate == SlotCount || slot.record.startedAt < attempt.startedAt)) {
                candidate = index;
                attempt = slot.record;
            }
        }
    }
    if (candidate == SlotCount) return;

    const int result = upload(attempt);
    Serial.printf("Sauce Mode Wi-Fi worker: minimum free stack=%u bytes\n",
                  unsigned(uxTaskGetStackHighWaterMark(nullptr)));
    QueueGuard guard;
    auto &slot = slots[candidate];
    if (strcmp(slot.record.id, attempt.id) != 0) return;
    slot.lastAttempt = millis();
    if (result == 204) {
        Serial.println("Sauce Mode: focus session saved to Firestore.");
        if (!erase(candidate)) slot.state = SlotState::Acknowledged;
    } else {
        if (result <= 0 || result == 429 || result >= 500) lastNetworkFailure = slot.lastAttempt;
        Serial.printf("Sauce Mode: focus session still pending (%d).\n", result);
    }
}

void discardStale() {
    QueueGuard guard;
    const int32_t epoch = devicePairingEpoch();
    for (size_t index = 0; index < SlotCount; ++index) {
        if (stale(slots[index], epoch) && !erase(index)) {
            Serial.printf("Sauce Mode: could not discard focus session slot %u.\n", unsigned(index));
        }
    }
}
}
