#pragma once

#if __has_include("config.local.h")
#include "config.local.h"
#endif

#ifndef CYD_FIREBASE_API_KEY
#define CYD_FIREBASE_API_KEY "YOUR_FIREBASE_API_KEY"
#endif
#ifndef CYD_FIREBASE_PROJECT_ID
#define CYD_FIREBASE_PROJECT_ID "YOUR_FIREBASE_PROJECT_ID"
#endif
#ifndef CYD_FIREBASE_AUTH_DOMAIN
#define CYD_FIREBASE_AUTH_DOMAIN "YOUR_PROJECT.firebaseapp.com"
#endif
#ifndef CYD_SETUP_WIFI_PASSWORD
#define CYD_SETUP_WIFI_PASSWORD "setup-change-me"
#endif

static const char FIREBASE_API_KEY[] = CYD_FIREBASE_API_KEY;
static const char FIREBASE_PROJECT_ID[] = CYD_FIREBASE_PROJECT_ID;
static const char FIREBASE_AUTH_DOMAIN[] = CYD_FIREBASE_AUTH_DOMAIN;
static const char SETUP_WIFI_PASSWORD[] = CYD_SETUP_WIFI_PASSWORD;

static const unsigned long MIN_FOCUS_SECONDS = 5;
static const unsigned long MAX_FOCUS_SECONDS = 8UL * 60UL * 60UL;
