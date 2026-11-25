#include "wifi_portal.h"

#include <WiFiManager.h>
#include <mbedtls/platform_util.h>

#include "wifi_setup.h"

namespace {
constexpr uint32_t PortalLifetime = 5 * 60 * 1000UL;
const IPAddress PortalAddress(192, 168, 4, 1);
WiFiManager portal;
uint32_t openedAt;

void showStatus(int http, const char *message, bool refresh = false) {
    String page = F("<!doctype html><html lang='en'><meta charset='utf-8'>"
                    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
                    "<title>Tomato Wi-Fi setup</title>");
    if (refresh) page += F("<meta http-equiv='refresh' content='2'>");
    page += F("<h1>Tomato Wi-Fi setup</h1><p>");
    page += message;
    page += F("</p><p><a href='/wifi'>Back to Wi-Fi settings</a></p></html>");
    portal.server->sendHeader("Cache-Control", "no-store");
    portal.server->send(http, "text/html; charset=utf-8", page);
}

void reportConnection() {
    char report[48];
    wifiReport(report);
    if (char *separator = strchr(report, '|')) *separator = '\0';
    if (!strcmp(report, "joining")) showStatus(200, "Connecting to Wi-Fi…", true);
    else if (!strcmp(report, "waiting-for-time")) showStatus(200, "Wi-Fi settings saved. Waiting for internet time.", true);
    else if (!strcmp(report, "checking")) showStatus(200, "Wi-Fi settings saved. Checking internet access.", true);
    else if (!strcmp(report, "ready")) showStatus(200, "Connected. You can close setup on the board.");
    else if (!strcmp(report, "backend-unreachable")) showStatus(200, "Wi-Fi settings saved. Firebase is unreachable.");
    else if (!strcmp(report, "save-failed")) showStatus(200, "The board could not save the new settings.");
    else if (!strcmp(report, "not-found")) showStatus(200, "Network not found. Check the name and try again.");
    else if (!strcmp(report, "join-failed")) showStatus(200, wifiJoinFailure());
    else showStatus(200, "Could not connect. Check the Wi-Fi settings and try again.");
}

void saveNetwork() {
    auto &server = *portal.server;
    const String host = server.hostHeader();
    const String origin = server.header("Origin");
    if (server.method() != HTTP_POST ||
        (host != "192.168.4.1" && host != "192.168.4.1:80") ||
        (!origin.isEmpty() && origin != "http://192.168.4.1")) {
        showStatus(403, "Open the setup page using the address shown on the board.");
        return;
    }
    const String ssid = server.arg("s");
    String password = server.arg("p");
    tomato::Network network{};
    const bool valid = tomato::makeNetwork(
        reinterpret_cast<const uint8_t *>(ssid.c_str()), ssid.length(),
        reinterpret_cast<const uint8_t *>(password.c_str()), password.length(), network);
    if (!password.isEmpty()) mbedtls_platform_zeroize(&password[0], password.length());
    const bool accepted = valid && !strcmp(submitNetwork(network), "joining|");
    mbedtls_platform_zeroize(&network, sizeof(network));
    if (!valid) {
        showStatus(400, "Use a network name up to 32 bytes and an 8–63 character ASCII password.");
    } else if (!accepted) {
        showStatus(409, "The board is busy. Try again in a moment.");
    } else {
        server.sendHeader("Cache-Control", "no-store");
        server.sendHeader("Location", "/tomato-status");
        server.send(303, "text/plain", "");
    }
}

void configureServer() {
    // WiFiManager appends its routes after this callback. Keep its scan and
    // captive portal pages, while sending saves to the Bluetooth Wi-Fi worker.
    portal.server.reset(new WebServer(PortalAddress, 80));
    const char *headers[] = {"Origin"};
    portal.server->collectHeaders(headers, 1);
    portal.server->on("/wifisave", HTTP_ANY, saveNetwork);
    portal.server->on("/tomato-status", HTTP_GET, reportConnection);
    for (const char *route : {"/erase", "/restart", "/update", "/u"}) {
        portal.server->on(route, HTTP_ANY, [] {
            portal.server->send(404, "text/plain", "Not found");
        });
    }
}
}

bool openWifiPortal(const char *name, const char *password) {
    portal.setDebugOutput(false);
    portal.setConfigPortalBlocking(false);
    portal.setRestorePersistent(false);
    portal.setAPStaticIPConfig(PortalAddress, PortalAddress, IPAddress(255, 255, 255, 0));
    const char *menu[] = {"wifi", "wifinoscan", "exit"};
    portal.setMenu(menu, 3);
    portal.setShowInfoErase(false);
    portal.setShowInfoUpdate(false);
    portal.setWebServerCallback(configureServer);
    portal.startConfigPortal(name, password);
    const bool active = portal.getConfigPortalActive();
    if (!active || WiFi.softAPIP() != PortalAddress) {
        if (active) closeWifiPortal();
        return false;
    }
    openedAt = millis();
    return true;
}

void closeWifiPortal() {
    if (portal.getConfigPortalActive()) portal.stopConfigPortal();
}

bool pollWifiPortal() {
    if (millis() - openedAt >= PortalLifetime) closeWifiPortal();
    else portal.process();
    return portal.getConfigPortalActive();
}
