#pragma once

#include <stdint.h>

void restoreDeviceLink();
bool deviceLinked();
int32_t devicePairingEpoch();
void confirmDeviceLink();
void refreshDeviceLink();
