#pragma once

#include <Preferences.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <XPT2046_Touchscreen.h>
#include <mbedtls/base64.h>
#include <memory>
#include <qrcode.h>

struct CydCredentials {
  String token;
  String refresh;
  uint32_t expires = 0;
};

bool hasCydToken();
bool fetchCydCredentials(const String &refresh, const String &authUid, CydCredentials &credentials);
bool applyCydCredentials(const CydCredentials &credentials);

#include "CYDActivities.h"

namespace {
constexpr int TouchClock = 25, TouchMiso = 39, TouchMosi = 32, TouchSelect = 33, TouchIrq = 36;
constexpr int FocusButtonPin = 22, ActivityButtonPin = 27;
constexpr int RedLed = 4, GreenLed = 16, BlueLed = 17;
constexpr uint16_t PanelBackground = 0xEF7B;
constexpr uint16_t PanelInk = 0x1146;
constexpr uint16_t ButtonFill = 0x234D;
constexpr uint32_t PairingLifetime = 10 * 60 * 1000UL;
constexpr uint32_t UploadRetryInterval = 30000UL;

TFT_eSPI display;
SPIClass touchBus(VSPI);
XPT2046_Touchscreen touch(TouchSelect, TouchIrq);
Preferences storage;
bool storageReady = false;
bool touchDown = false;
bool claimCheckPending = false;
uint32_t lastClaimCheck = 0;
uint32_t lastUploadAttempt = 0;
bool retryRequested = false;
bool pendingUploadInProgress = false;
int pendingUploadResult = 0;
uint32_t tokenDeadline = 0;
String deviceAuthUid;
String deviceRefreshToken;
String pairingUrl;
uint32_t pairingStarted = 0;
String screenMessage;
String drawnScreen;
bool activitySettings = false;

struct Button {
  int pin;
  bool rawDown = false;
  bool stableDown = false;
  uint32_t changedAt = 0;

  explicit Button(int inputPin) : pin(inputPin) {}

  bool pressed() {
    const bool down = digitalRead(pin) == LOW;
    if (rawDown != down) {
      rawDown = down;
      changedAt = millis();
    }
    if (stableDown != rawDown && millis() - changedAt >= 35) {
      stableDown = rawDown;
      return stableDown;
    }
    return false;
  }
};

Button focusButton(FocusButtonPin);
Button activityButton(ActivityButtonPin);

bool saveIdentity(const String &authUid, const String &refresh, const String &owner) {
  JsonDocument identity;
  identity["project"] = FIREBASE_PROJECT_ID;
  identity["uid"] = authUid;
  identity["refresh"] = refresh;
  identity["owner"] = owner;
  String saved;
  serializeJson(identity, saved);
  if (!storageReady || storage.putString("identity", saved) != saved.length()) {
    screenMessage = "Could not save device sign-in.";
    lastUploadError = screenMessage;
    return false;
  }
  return true;
}

void setDeviceToken(const String &token, uint32_t validSeconds) {
  currentIdToken = token;
  tokenDeadline = millis() + (min(validSeconds, uint32_t{3600}) - 30) * 1000UL;
}

String encodeFormValue(const String &value) {
  constexpr char hex[] = "0123456789ABCDEF";
  String encoded;
  encoded.reserve(value.length());
  for (size_t index = 0; index < value.length(); ++index) {
    const uint8_t byte = static_cast<uint8_t>(value[index]);
    if ((byte >= '0' && byte <= '9') || (byte >= 'a' && byte <= 'z') ||
        (byte >= 'A' && byte <= 'Z') || byte == '-' || byte == '_' || byte == '.') {
      encoded += static_cast<char>(byte);
    } else {
      encoded += '%';
      encoded += hex[byte >> 4];
      encoded += hex[byte & 15];
    }
  }
  return encoded;
}

bool createDeviceIdentity() {
  String response;
  const int status = googleRequest(
      "https://identitytoolkit.googleapis.com/v1/accounts:signUp?key=" + String(FIREBASE_API_KEY),
      "POST", "{\"returnSecureToken\":true}", "", response);
  if (status != 200) {
    Serial.println("Device identity setup failed: " + googleError(response, "Firebase connection failed."));
    screenMessage = "Check Firebase device setup.";
    return false;
  }
  JsonDocument credentials;
  if (deserializeJson(credentials, response)) return false;
  const String uid = credentials["localId"] | "";
  const String refresh = credentials["refreshToken"] | "";
  const String token = credentials["idToken"] | "";
  const uint32_t expires = String(credentials["expiresIn"] | "").toInt();
  if (!safeDocumentId(uid, 128) || refresh.isEmpty() || token.isEmpty() || expires <= 30) {
    screenMessage = "Invalid Firebase response.";
    return false;
  }
  if (!saveIdentity(uid, refresh, "")) return false;
  deviceAuthUid = uid;
  deviceRefreshToken = refresh;
  setDeviceToken(token, expires);
  return true;
}

String bindingUrl() {
  return firestoreDocumentsUrl() + "deviceBindings/" + deviceAuthUid;
}

enum class Binding { Unavailable, Waiting, Paired };

Binding fetchBinding() {
  String response;
  const int status = googleRequest(bindingUrl(), "GET", "", currentIdToken, response);
  if (status == 404) return Binding::Waiting;
  if (status != 200) {
    screenMessage = "Cannot check pairing. Try again.";
    return Binding::Unavailable;
  }
  JsonDocument binding;
  if (deserializeJson(binding, response)) return Binding::Unavailable;
  const String owner = binding["fields"]["ownerUid"]["stringValue"] | "";
  if (owner.isEmpty()) return Binding::Waiting;
  if (!safeDocumentId(owner, 128) ||
      (binding["fields"]["deviceId"]["stringValue"] | String()) != deviceId) {
    screenMessage = "Pairing does not match this device.";
    return Binding::Unavailable;
  }
  if (currentUid != owner && !saveIdentity(deviceAuthUid, deviceRefreshToken, owner)) {
    return Binding::Unavailable;
  }
  currentUid = owner;
  CydActivities::setCloudOwner(deviceAuthUid);
  pairingUrl = "";
  screenMessage = "Device paired";
  return Binding::Paired;
}

void drawHeader(const char *title) {
  display.fillScreen(PanelBackground);
  display.fillRect(0, 0, 320, 38, PanelInk);
  display.setTextColor(TFT_WHITE, PanelInk);
  display.drawString(title, 14, 10, 2);
  display.setTextColor(PanelInk, PanelBackground);
}

void drawCentered(const String &label, int32_t y, uint8_t font = 2) {
  display.drawCentreString(label, 160, y, font);
}

void drawButton(const char *label, int32_t x, int32_t y, int32_t width) {
  display.fillRoundRect(x, y, width, 54, 7, ButtonFill);
  display.setTextColor(TFT_WHITE, ButtonFill);
  display.drawCentreString(label, x + width / 2, y + 18, 2);
  display.setTextColor(PanelInk, PanelBackground);
}

bool drawPairingCode() {
  // Version 8 leaves space for the UID, code, and default Firebase Hosting origin.
  constexpr uint8_t version = 8;
  uint8_t pixels[512];
  QRCode qr;
  if (qrcode_getBufferSize(version) > sizeof(pixels) ||
      qrcode_initText(&qr, pixels, version, ECC_LOW, pairingUrl.c_str()) != 0) return false;
  constexpr int32_t scale = 3;
  const int32_t area = (qr.size + 8) * scale;
  const int32_t left = (320 - area) / 2;
  constexpr int32_t top = 60;
  display.fillRect(left, top, area, area, TFT_WHITE);
  display.startWrite();
  for (int32_t y = 0; y < qr.size; ++y) {
    for (int32_t x = 0; x < qr.size; ++x) {
      if (qrcode_getModule(&qr, x, y)) {
        display.fillRect(left + (x + 4) * scale, top + (y + 4) * scale, scale, scale, TFT_BLACK);
      }
    }
  }
  display.endWrite();
  return true;
}

void drawScreen() {
  if (hasActive) {
    const uint32_t elapsed = (millis() - activeFocus.startedMillis) / 1000;
    const uint32_t remaining = elapsed < activeFocus.plannedSeconds ? activeFocus.plannedSeconds - elapsed : 0;
    const String screen = "active:" + String(remaining);
    if (drawnScreen == screen) return;
    if (!drawnScreen.startsWith("active:")) {
      drawHeader("Focus in progress");
      drawCentered(activeFocus.label, 56);
      drawButton("Finish early", 18, 163, 284);
    } else {
      display.fillRect(0, 85, 320, 62, PanelBackground);
    }
    char countdown[12];
    snprintf(countdown, sizeof(countdown), "%02lu:%02lu",
             static_cast<unsigned long>(remaining / 60), static_cast<unsigned long>(remaining % 60));
    drawCentered(countdown, 87, 6);
    drawnScreen = screen;
    return;
  }

  const bool wifiConnected = WiFi.status() == WL_CONNECTED;
  const bool networkReady = wifiConnected && clockReady();
  const String localAddress = wifiConnected ? WiFi.localIP().toString() : String();
  const String screen = pairingUrl + "|" + screenMessage + "|" + lastUploadError +
                        "|" + String(hasPending) + "|" + String(networkReady) + "|" +
                        currentUid + "|" + String(CydActivities::selected) + "|" +
                        CydActivities::revision + "|" + String(activitySettings) + "|" +
                        localAddress + "|" + String(CydActivities::synced()) + "|" +
                        String(retryRequested) + "|" + String(pendingUploadInProgress) + "|" +
                        String(pendingUploadResult);
  if (drawnScreen == screen) return;
  drawnScreen = screen;
  drawHeader(activitySettings ? "Settings" : "Pomodoro");
  if (!pairingUrl.isEmpty()) {
    drawCentered("Scan once to pair your Google account", 42);
    if (!drawPairingCode()) drawCentered("Pairing link is in Serial Monitor.", 116);
  } else if (currentUid.isEmpty()) {
    drawCentered(screenMessage.isEmpty() ? "Pair your Google account" : screenMessage, 73);
    drawCentered(networkReady ? "Keep this screen open during setup" : "Waiting for Wi-Fi and internet time", 108);
    if (networkReady) drawButton("Pair device", 18, 163, 284);
  } else if (activitySettings) {
    drawCentered("Activity editor", 55, 4);
    drawCentered(localAddress.isEmpty() ? "Connect this board to Wi-Fi" : "http://" + localAddress, 95, 4);
    drawCentered(CydActivities::synced() ? "Activity list synced to Firestore" : "Firestore sync pending", 131);
    drawButton("Back", 18, 164, 284);
  } else if (hasPending) {
    if (pendingUploadInProgress) {
      drawCentered("Uploading session", 64, 4);
      drawCentered("Waiting for Firestore", 110);
    } else {
      const char *title = pendingUploadResult == 403 ? "Firestore denied upload" :
                          pendingUploadResult ? "Upload failed" : "Session waiting to upload";
      drawCentered(title, 64, 4);
      const char *next = !wifiConnected ? "Waiting for Wi-Fi" :
                         !networkReady ? "Waiting for internet time" :
                         retryRequested ? "Retry queued" : "The device will retry automatically";
      drawCentered(next, 110);
      if (!lastUploadError.isEmpty()) drawCentered(lastUploadError.substring(0, 43), 133);
      drawButton(retryRequested ? "Retry queued" : "Retry now", 18, 163, 284);
    }
  } else {
    display.setTextColor(TFT_WHITE, PanelInk);
    display.drawString("Settings", 239, 10, 2);
    display.setTextColor(PanelInk, PanelBackground);
    drawCentered(screenMessage.isEmpty() ? "Choose an activity" : screenMessage, 56);
    if (!CydActivities::count) {
      drawCentered("No activities", 93, 4);
      drawCentered("Add one using the activity editor", 149);
    } else {
      const String &name = CydActivities::items[CydActivities::selected].name;
      drawCentered(name, 93, display.textWidth(name, 4) <= 300 ? 4 : 2);
    }
    if (CydActivities::count && clockReady()) {
      drawButton("Next activity", 18, 163, 132);
      drawButton("Start focus", 162, 163, 140);
    } else if (CydActivities::count) {
      drawCentered("Waiting for internet time", 172);
    }
  }
}

void beginPairing();
}

bool hasCydToken() {
  return !currentIdToken.isEmpty() && static_cast<int32_t>(tokenDeadline - millis()) > 0;
}

bool fetchCydCredentials(const String &refresh, const String &authUid, CydCredentials &credentials) {
  String response;
  const int status = googleRequestWithType(
      "https://securetoken.googleapis.com/v1/token?key=" + String(FIREBASE_API_KEY), "POST",
      "grant_type=refresh_token&refresh_token=" + encodeFormValue(refresh), "", response,
      "application/x-www-form-urlencoded");
  JsonDocument result;
  if (status != 200 || deserializeJson(result, response) || (result["user_id"] | String()) != authUid) return false;
  credentials.token = result["id_token"] | "";
  credentials.refresh = result["refresh_token"] | "";
  credentials.expires = String(result["expires_in"] | "").toInt();
  return !credentials.token.isEmpty() && !credentials.refresh.isEmpty() && credentials.expires > 30;
}

bool applyCydCredentials(const CydCredentials &credentials) {
  if (credentials.refresh != deviceRefreshToken) {
    if (!saveIdentity(deviceAuthUid, credentials.refresh, currentUid)) return false;
    deviceRefreshToken = credentials.refresh;
  }
  setDeviceToken(credentials.token, credentials.expires);
  return true;
}

bool ensureCydToken() {
  if (hasCydToken()) return true;
  if (deviceRefreshToken.isEmpty()) {
    lastUploadError = "The device needs to be paired.";
    return false;
  }
  CydCredentials credentials;
  if (fetchCydCredentials(deviceRefreshToken, deviceAuthUid, credentials)) return applyCydCredentials(credentials);
  lastUploadError = "Could not renew the device credential.";
  return false;
}

void logCydTokenClaims() {
  Serial.println("Expected Firebase project: " + String(FIREBASE_PROJECT_ID));
  Serial.println("Stored CYD Firebase UID: " + deviceAuthUid);
  const int firstDot = currentIdToken.indexOf('.');
  const int secondDot = currentIdToken.indexOf('.', firstDot + 1);
  const int payloadLength = secondDot - firstDot - 1;
  if (firstDot < 0 || payloadLength <= 0 || payloadLength > 4096) {
    Serial.println("Could not read Firebase token claims.");
    return;
  }
  // Inspect claim metadata for troubleshooting. Firestore verifies the token.
  String payload = currentIdToken.substring(firstDot + 1, secondDot);
  payload.replace('-', '+');
  payload.replace('_', '/');
  const size_t padding = (4 - payload.length() % 4) % 4;
  for (size_t i = 0; i < padding; ++i) payload += '=';
  const size_t capacity = payload.length() / 4 * 3;
  std::unique_ptr<uint8_t[]> decoded(new (std::nothrow) uint8_t[capacity]);
  size_t length = 0;
  JsonDocument filter;
  filter["aud"] = true;
  filter["sub"] = true;
  filter["firebase"]["sign_in_provider"] = true;
  JsonDocument claims;
  if (!decoded || mbedtls_base64_decode(decoded.get(), capacity, &length,
          reinterpret_cast<const uint8_t *>(payload.c_str()), payload.length()) != 0 ||
      deserializeJson(claims, decoded.get(), length, DeserializationOption::Filter(filter))) {
    Serial.println("Could not read Firebase token claims.");
    return;
  }
  Serial.println("Firebase token project: " + (claims["aud"] | String("(missing)")));
  Serial.println("Firebase token UID: " + (claims["sub"] | String("(missing)")));
  Serial.println("Firebase token provider: " +
                 (claims["firebase"]["sign_in_provider"] | String("(missing)")));
}

String describeCydSessionDenial(const String &writeResponse) {
  static String diagnosedSession;
  static String diagnosis;
  if (diagnosedSession == pendingFocus.sessionId) return diagnosis;

  diagnosedSession = pendingFocus.sessionId;
  Serial.println("Session upload denied (HTTP 403): " +
                 googleError(writeResponse, "No error message from Firestore."));
  logCydTokenClaims();
  String response;
  const int status = googleRequest(bindingUrl(), "GET", "", currentIdToken, response);
  if (status == 404) {
    diagnosis = "Pairing record missing in Firestore.";
  } else if (status != 200) {
    diagnosis = "Could not verify pairing. Check Firebase.";
    Serial.println("Reading device pairing returned " + String(status) + ": " +
                   googleError(response, "No error message from Firestore."));
  } else {
    JsonDocument binding;
    if (deserializeJson(binding, response)) {
      diagnosis = "Could not read the pairing record.";
    } else if ((binding["fields"]["ownerUid"]["stringValue"] | String()) != pendingFocus.ownerUid ||
               (binding["fields"]["deviceId"]["stringValue"] | String()) != deviceId) {
      diagnosis = "Pairing details do not match this session.";
    } else {
      diagnosis = "Pairing matches. Check Firestore rules.";
    }
  }
  Serial.println(diagnosis);
  return diagnosis;
}

void storeCydPending() {
  pendingUploadResult = 0;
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
  if (!storageReady || storage.putString("pending", saved) != saved.length()) {
    lastUploadError = "This session is waiting in memory only.";
    Serial.println(lastUploadError);
  }
}

void clearCydPending() {
  if (storageReady && storage.isKey("pending") && !storage.remove("pending")) {
    Serial.println("Could not clear the saved queue. A retry uses the same document ID.");
  }
}

namespace {
void beginPairing() {
  if (!configured()) {
    screenMessage = "Fill in Firebase settings first.";
    return;
  }
  if (!storageReady) {
    screenMessage = "Device storage is unavailable.";
    return;
  }
  if (deviceAuthUid.isEmpty() && !createDeviceIdentity()) return;
  if (!ensureCydToken()) {
    screenMessage = "Device sign-in failed. Try again.";
    return;
  }
  if (fetchBinding() != Binding::Waiting) return;

  const String code = randomHex(16);
  JsonDocument binding;
  JsonObject fields = binding["fields"].to<JsonObject>();
  fields["deviceId"]["stringValue"] = deviceId;
  fields["ownerUid"]["stringValue"] = "";
  fields["code"]["stringValue"] = code;
  fields["expiresAt"]["timestampValue"] = isoTimestamp(time(nullptr) + PairingLifetime / 1000);
  String payload;
  serializeJson(binding, payload);
  String response;
  if (googleRequest(bindingUrl(), "PATCH", payload, currentIdToken, response) != 200) {
    Serial.println("Could not create pairing: " + googleError(response, "Firebase connection failed."));
    screenMessage = "Could not open pairing. Try again.";
    claimCheckPending = true;
    return;
  }
  pairingUrl = "https://" + String(FIREBASE_AUTH_DOMAIN) + "/esp32-pair/#" + deviceAuthUid + "." + code;
  pairingStarted = millis();
  lastClaimCheck = pairingStarted;
  Serial.println("One-time pairing link: " + pairingUrl);
}

void focusAction() {
  if (!pairingUrl.isEmpty() || activitySettings) return;
  if (hasActive) {
    finishFocus(false);
  } else if (hasPending) {
    if (retryRequested || pendingUploadInProgress) return;
    retryRequested = true;
    Serial.println("Session retry requested.");
    drawScreen();
  } else if (!currentUid.isEmpty() && clockReady() && CydActivities::count) {
    const auto &activity = CydActivities::items[CydActivities::selected];
    beginFocus(activity.id, activity.name, activity.seconds);
  }
}

void nextActivity() {
  if (currentUid.isEmpty() || hasActive || hasPending || activitySettings || !clockReady() ||
      !CydActivities::count) return;
  CydActivities::selected = (CydActivities::selected + 1) % CydActivities::count;
  screenMessage = "";
}

void handleTouch() {
  if (!touch.touched()) {
    touchDown = false;
    return;
  }
  if (touchDown) return;
  touchDown = true;
  const TS_Point point = touch.getPoint();
  const int32_t x = constrain(map(point.x, 300, 3900, 0, 319), 0, 319);
  const int32_t y = constrain(map(point.y, 200, 3700, 0, 239), 0, 239);
  if (hasPending) {
    // Give the full-width retry button extra tolerance for resistive panel calibration.
    if (y >= 151 && y <= 231) focusAction();
    else Serial.printf("Touch outside Retry now (x=%ld, y=%ld).\n",
                       static_cast<long>(x), static_cast<long>(y));
    return;
  }
  if (!currentUid.isEmpty() && !hasActive && !hasPending && !activitySettings && x >= 227 && y < 38) {
    activitySettings = true;
    return;
  }
  if (x < 18 || x >= 302 || y < 163 || y >= 217 || !pairingUrl.isEmpty()) return;
  if (activitySettings) {
    activitySettings = false;
  } else if (currentUid.isEmpty()) {
    if (WiFi.status() == WL_CONNECTED && clockReady()) beginPairing();
  } else if (hasActive || x >= 162) {
    focusAction();
  } else if (x < 150) {
    nextActivity();
  }
}

void updateLed() {
  const bool pending = hasPending;
  const bool ready = !currentUid.isEmpty() && clockReady() && !hasActive && !pending;
  const bool busy = hasActive || currentUid.isEmpty();
  digitalWrite(RedLed, pending ? LOW : HIGH);
  digitalWrite(GreenLed, ready ? LOW : HIGH);
  digitalWrite(BlueLed, busy ? LOW : HIGH);
}
}

void beginCyd() {
  pinMode(FocusButtonPin, INPUT_PULLUP);
  pinMode(ActivityButtonPin, INPUT_PULLUP);
  for (const int pin : {RedLed, GreenLed, BlueLed}) {
    pinMode(pin, OUTPUT);
    digitalWrite(pin, HIGH);
  }
  updateLed();
  display.init();
  display.setRotation(1);
  touchBus.begin(TouchClock, TouchMiso, TouchMosi, TouchSelect);
  touch.begin(touchBus);
  touch.setRotation(1);
  drawHeader("Pomodoro");
  drawCentered("Connecting to Wi-Fi", 104, 4);
#ifdef ST7789_DRIVER
  Serial.println("CYD display initialized (ST7789).");
#else
  Serial.println("CYD display initialized (ILI9341).");
#endif
}

void showCydWifiSetup(const IPAddress &address) {
  drawHeader("Wi-Fi setup");
  drawCentered("Join this hotspot from your phone or laptop", 62);
  drawCentered(setupSsid, 96, 4);
  drawCentered("Open http://" + address.toString(), 147);
}

void loadCydState() {
  storageReady = storage.begin("focus-cyd");
  if (!storageReady) return;
  CydActivities::load(storage);
  JsonDocument identity;
  if (storage.isKey("identity") && !deserializeJson(identity, storage.getString("identity")) &&
      (identity["project"] | String()) == FIREBASE_PROJECT_ID) {
    const String uid = identity["uid"] | "";
    const String refresh = identity["refresh"] | "";
    const String owner = identity["owner"] | "";
    if (safeDocumentId(uid, 128) && !refresh.isEmpty() && (owner.isEmpty() || safeDocumentId(owner, 128))) {
      deviceAuthUid = uid;
      deviceRefreshToken = refresh;
      currentUid = owner;
      CydActivities::setCloudOwner(deviceAuthUid);
      claimCheckPending = owner.isEmpty();
    }
  }
  JsonDocument record;
  if (!currentUid.isEmpty() && storage.isKey("pending") &&
      !deserializeJson(record, storage.getString("pending")) &&
      (record["project"] | String()) == FIREBASE_PROJECT_ID && (record["owner"] | String()) == currentUid) {
    pendingFocus.ownerUid = currentUid;
    pendingFocus.sessionId = record["id"] | "";
    pendingFocus.activityId = record["activity"] | "";
    pendingFocus.label = record["label"] | "";
    pendingFocus.startedAt = record["start"] | 0LL;
    pendingFocus.endedAt = record["end"] | 0LL;
    pendingFocus.plannedSeconds = record["planned"] | 0U;
    pendingFocus.actualSeconds = record["actual"] | 0U;
    pendingFocus.outcome = record["outcome"] | "";
    hasPending = safeDocumentId(pendingFocus.sessionId, 64) && safeDocumentId(pendingFocus.activityId, 64);
  }
  lastUploadAttempt = millis() - UploadRetryInterval;
}

void runCyd() {
  drawScreen();
  updateLed();
  handleTouch();
  if (focusButton.pressed()) focusAction();
  if (activityButton.pressed()) nextActivity();
  server.handleClient();
  CydActivities::finishSync();
  const uint32_t now = millis();
  if (!pairingUrl.isEmpty() && now - pairingStarted >= PairingLifetime) {
    pairingUrl = "";
    screenMessage = "Pairing link expired. Try again.";
    claimCheckPending = true;
  }
  if (WiFi.status() != WL_CONNECTED || !clockReady()) return;
  if ((claimCheckPending || !pairingUrl.isEmpty()) && now - lastClaimCheck >= 3500UL) {
    lastClaimCheck = now;
    claimCheckPending = false;
    if (ensureCydToken()) fetchBinding();
  }
  if (CydActivities::syncRunning()) return;
  if (hasPending && (retryRequested || now - lastUploadAttempt >= UploadRetryInterval)) {
    retryRequested = false;
    pendingUploadInProgress = true;
    drawScreen();
    Serial.println("Uploading pending session.");
    const int status = uploadPending();
    lastUploadAttempt = millis();
    pendingUploadInProgress = false;
    pendingUploadResult = status == 200 ? 0 : status;
    if (status == 200) screenMessage = "Session saved";
    else Serial.println("Session remains pending. Upload result: " + String(status));
    drawScreen();
    return;
  }
  if (!hasActive && !hasPending) CydActivities::sync(deviceAuthUid, deviceRefreshToken);
}
