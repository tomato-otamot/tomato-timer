#pragma once

enum class AppSetup { Off, Starting, Open, Closing, Failed };

bool prepareAppSetup(const char *name, const char *password);
bool peerVerified();
AppSetup appSetupStatus();
void openAppSetup();
void closeAppSetup();
void serviceAppSetup();
