#include "device_auth.h"

#include <ArduinoJson.h>
#include <Preferences.h>
#include <mbedtls/base64.h>
#include <memory>

#include "config.h"
#include "firebase_client.h"

namespace DeviceAuth {
namespace {
constexpr uint32_t PairingLifetime = 10 * 60 * 1000UL;
constexpr uint32_t ClaimCheckInterval = 3500UL;

Preferences *flash = nullptr;
bool claimCheckPending = false;
uint32_t lastClaimCheck = 0;
uint32_t tokenDeadline = 0;
uint32_t pairingStarted = 0;
String deviceAuthUid;
String deviceRefreshToken;
String currentUid;
String currentIdToken;
String activePairingUrl;
String lastPairingMessage;
String lastTokenError;

bool saveIdentity(const String &authUid, const String &refresh, const String &owner) {
  JsonDocument identity;
  identity["project"] = FIREBASE_PROJECT_ID;
  identity["uid"] = authUid;
  identity["refresh"] = refresh;
  identity["owner"] = owner;
  String saved;
  serializeJson(identity, saved);
  if (!flash || flash->putString("identity", saved) != saved.length()) {
    lastPairingMessage = "Could not save device sign-in.";
    lastTokenError = lastPairingMessage;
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
  const int status = Firebase::request(
      "https://identitytoolkit.googleapis.com/v1/accounts:signUp?key=" + String(FIREBASE_API_KEY),
      "POST", "{\"returnSecureToken\":true}", "", response);
  if (status != 200) {
    Serial.println("Device identity setup failed: " + Firebase::errorMessage(response, "Firebase connection failed."));
    lastPairingMessage = "Check Firebase device setup.";
    return false;
  }
  JsonDocument credentials;
  if (deserializeJson(credentials, response)) return false;
  const String uid = credentials["localId"] | "";
  const String refresh = credentials["refreshToken"] | "";
  const String token = credentials["idToken"] | "";
  const uint32_t expires = String(credentials["expiresIn"] | "").toInt();
  if (!Firebase::safeDocumentId(uid, 128) || refresh.isEmpty() || token.isEmpty() || expires <= 30) {
    lastPairingMessage = "Invalid Firebase response.";
    return false;
  }
  if (!saveIdentity(uid, refresh, "")) return false;
  deviceAuthUid = uid;
  deviceRefreshToken = refresh;
  setDeviceToken(token, expires);
  return true;
}

enum class Binding { Unavailable, Waiting, Paired };

Binding fetchBinding() {
  String response;
  const int status = Firebase::request(bindingUrl(), "GET", "", currentIdToken, response);
  if (status == 404) return Binding::Waiting;
  if (status != 200) {
    lastPairingMessage = "Cannot check pairing. Try again.";
    return Binding::Unavailable;
  }
  JsonDocument binding;
  if (deserializeJson(binding, response)) return Binding::Unavailable;
  const String owner = binding["fields"]["ownerUid"]["stringValue"] | "";
  if (owner.isEmpty()) return Binding::Waiting;
  if (!Firebase::safeDocumentId(owner, 128) ||
      (binding["fields"]["deviceId"]["stringValue"] | String()) != deviceId()) {
    lastPairingMessage = "Pairing does not match this device.";
    return Binding::Unavailable;
  }
  if (currentUid != owner && !saveIdentity(deviceAuthUid, deviceRefreshToken, owner)) {
    return Binding::Unavailable;
  }
  currentUid = owner;
  activePairingUrl = "";
  lastPairingMessage = "";
  return Binding::Paired;
}
}

const String &deviceId() {
  static const String id = []() {
    char buffer[24];
    snprintf(buffer, sizeof(buffer), "esp32-%012llx",
             static_cast<unsigned long long>(ESP.getEfuseMac()));
    return String(buffer);
  }();
  return id;
}

const String &deviceUid() { return deviceAuthUid; }
const String &ownerUid() { return currentUid; }
const String &refreshToken() { return deviceRefreshToken; }
const String &idToken() { return currentIdToken; }
const String &pairingUrl() { return activePairingUrl; }
const String &pairingMessage() { return lastPairingMessage; }
const String &tokenError() { return lastTokenError; }

void clearToken() {
  currentIdToken = "";
}

String bindingUrl() {
  return Firebase::documentsUrl() + "deviceBindings/" + deviceAuthUid;
}

bool tokenIsCurrent() {
  return !currentIdToken.isEmpty() && static_cast<int32_t>(tokenDeadline - millis()) > 0;
}

bool refreshCredentials(const String &refresh, const String &authUid, Credentials &credentials) {
  String response;
  const int status = Firebase::request(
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

bool applyCredentials(const Credentials &credentials) {
  if (credentials.refresh != deviceRefreshToken) {
    if (!saveIdentity(deviceAuthUid, credentials.refresh, currentUid)) return false;
    deviceRefreshToken = credentials.refresh;
  }
  setDeviceToken(credentials.token, credentials.expires);
  return true;
}

bool ensureToken() {
  if (tokenIsCurrent()) return true;
  if (deviceRefreshToken.isEmpty()) {
    lastTokenError = "The device needs to be paired.";
    return false;
  }
  Credentials credentials;
  if (refreshCredentials(deviceRefreshToken, deviceAuthUid, credentials)) return applyCredentials(credentials);
  lastTokenError = "Could not renew the device credential.";
  return false;
}

void logTokenClaims() {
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

void startPairing() {
  if (!Firebase::configured()) {
    lastPairingMessage = "Fill in Firebase settings first.";
    return;
  }
  if (!flash) {
    lastPairingMessage = "Device storage is unavailable.";
    return;
  }
  if (deviceAuthUid.isEmpty() && !createDeviceIdentity()) return;
  if (!ensureToken()) {
    lastPairingMessage = "Device sign-in failed. Try again.";
    return;
  }
  if (fetchBinding() != Binding::Waiting) return;

  const String code = Firebase::randomHex(16);
  JsonDocument binding;
  JsonObject fields = binding["fields"].to<JsonObject>();
  fields["deviceId"]["stringValue"] = deviceId();
  fields["ownerUid"]["stringValue"] = "";
  fields["code"]["stringValue"] = code;
  fields["expiresAt"]["timestampValue"] = Firebase::isoTimestamp(time(nullptr) + PairingLifetime / 1000);
  String payload;
  serializeJson(binding, payload);
  String response;
  if (Firebase::request(bindingUrl(), "PATCH", payload, currentIdToken, response) != 200) {
    Serial.println("Could not create pairing: " + Firebase::errorMessage(response, "Firebase connection failed."));
    lastPairingMessage = "Could not open pairing. Try again.";
    claimCheckPending = true;
    return;
  }
  activePairingUrl = "https://" + String(FIREBASE_AUTH_DOMAIN) + "/esp32-pair/#" + deviceAuthUid + "." + code;
  pairingStarted = millis();
  lastClaimCheck = pairingStarted;
  Serial.println("One-time pairing link: " + activePairingUrl);
}

void restore(Preferences &storage) {
  flash = &storage;
  JsonDocument identity;
  if (storage.isKey("identity") && !deserializeJson(identity, storage.getString("identity")) &&
      (identity["project"] | String()) == FIREBASE_PROJECT_ID) {
    const String uid = identity["uid"] | "";
    const String refresh = identity["refresh"] | "";
    const String owner = identity["owner"] | "";
    if (Firebase::safeDocumentId(uid, 128) && !refresh.isEmpty() && (owner.isEmpty() || Firebase::safeDocumentId(owner, 128))) {
      deviceAuthUid = uid;
      deviceRefreshToken = refresh;
      currentUid = owner;
      claimCheckPending = owner.isEmpty();
    }
  }
}

void pollPairing(uint32_t now, bool networkReady) {
  if (!activePairingUrl.isEmpty() && now - pairingStarted >= PairingLifetime) {
    activePairingUrl = "";
    lastPairingMessage = "Pairing link expired. Try again.";
    claimCheckPending = true;
  }
  if (!networkReady) return;
  if ((claimCheckPending || !activePairingUrl.isEmpty()) && now - lastClaimCheck >= ClaimCheckInterval) {
    lastClaimCheck = now;
    claimCheckPending = false;
    if (ensureToken()) fetchBinding();
  }
}
}
