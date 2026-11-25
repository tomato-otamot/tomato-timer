#pragma once

#include <Arduino.h>

class Preferences;

namespace DeviceAuth {
struct Credentials {
  String token;
  String refresh;
  uint32_t expires = 0;
};

const String &deviceId();
const String &deviceUid();
const String &ownerUid();
const String &refreshToken();
const String &idToken();
const String &pairingUrl();
const String &pairingMessage();
const String &tokenError();

void restore(Preferences &storage);
void startPairing();
void pollPairing(uint32_t now, bool networkReady);

bool tokenIsCurrent();
bool refreshCredentials(const String &refresh, const String &uid, Credentials &credentials);
bool applyCredentials(const Credentials &credentials);
bool ensureToken();
void clearToken();

String bindingUrl();
void logTokenClaims();
}
