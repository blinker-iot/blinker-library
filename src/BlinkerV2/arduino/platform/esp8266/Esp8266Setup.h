#ifndef BLINKER_ESP8266_LAB_SETUP_H
#define BLINKER_ESP8266_LAB_SETUP_H
#if !defined(ARDUINO_ARCH_ESP8266) || !defined(BLINKER_ESP8266_SETUP_LAB) || BLINKER_ESP8266_SETUP_LAB != 1
#error "This is a lab-only ESP8266 reference"
#endif

#include "Esp8266SetupHttp.h"
#include "../../ports/arduino/HardwareRandom.h"
#include "../../ports/esp8266/Esp8266WiFi.h"
#include <ESP8266WiFi.h>
extern "C" {
#include <user_interface.h>
}

namespace blinker { namespace esp8266_setup {

// Single purpose server. Only fixed-path POST with a bounded application/jose
// body. No query strings, form fields, logging, redirects or CORS.
class SetupWindow {
public:
    SetupWindow() : session_(random_), server_(IPAddress(192, 168, 4, 1), 80) {}

    // Call once BEFORE opening the normal product. No activation on a timeout,
    // reboot, WiFi disconnect, or failed cloud session.
    bool run(uint8_t button, const uint8_t (&key)[32], const char* apPassword,
             WifiCredentialProfile& candidate, void (*waiting)()) {
        if (!apPassword || strlen(apPassword) < 16 || strlen(apPassword) > 63) return false;
        for (const char* p = apPassword; *p; ++p) {
            if (*p < 32 || *p > 126) return false;
        }
        pinMode(button, INPUT_PULLUP);
        const uint32_t started = millis();
        while (uint32_t(millis() - started) < 3000U) {
            if (digitalRead(button) != LOW) return false;
            delay(10);
        }
        return serve(key, apPassword, candidate, waiting, ESP.getChipId());
    }

#if defined(BLINKER_ESP8266_BOOTSTRAP_WINDOW) && BLINKER_ESP8266_BOOTSTRAP_WINDOW == 1
    // Explicit board-bound commissioning image only. Caller verifies empty
    // independent media first and never calls this on a normal reconnect.
    bool firstNetwork(const uint8_t (&expected)[6], const uint8_t (&key)[32],
                      const char (&apPassword)[33], WifiCredentialProfile& candidate) {
        uint8_t mac[6] = {};
        if (!wifi_get_macaddr(STATION_IF, mac) || memcmp(mac, expected, 6) ||
            (mac[0] & 1) || apPassword[32] || strlen(apPassword) != 32) return false;
        for (size_t i = 0; i < 32; ++i) if (apPassword[i] < 33 || apPassword[i] > 126) return false;
        const uint32_t suffix = (uint32_t(mac[3]) << 16) | (uint32_t(mac[4]) << 8) | mac[5];
        return serve(key, apPassword, candidate, [](){}, suffix);
    }
#endif

private:
    bool serve(const uint8_t (&key)[32], const char* apPassword,
               WifiCredentialProfile& candidate, void (*waiting)(), uint32_t suffix) {
        if (!session_.open(millis(), key)) return false;
        char ssid[24];
        snprintf(ssid, sizeof(ssid), "BL8266-%06lX", static_cast<unsigned long>(suffix));
        WiFi.persistent(false);
        const IPAddress address(192, 168, 4, 1);
        const bool ready = WiFi.mode(WIFI_OFF) && WiFi.softAP(ssid, apPassword, 1, false, 1) &&
                           WiFi.getMode() == WIFI_AP && WiFi.softAPIP() == address;
        bool accepted = false;
        if (ready) {
            server_.begin();
            while (session_.active(millis())) {
                waiting();
                WiFiClient client = server_.accept();
                if (client) {
                    client.setTimeout(700U);
                    const size_t n = readPost(client);
                    if (n) {
                        const bool ok = session_.receive(millis(), token_, n, reply_, candidate, accepted);
                        client.print(ok ? F("HTTP/1.1 200 OK\r\n") : F("HTTP/1.1 403 Forbidden\r\n"));
                        client.print(F("Cache-Control: no-store\r\nContent-Type: application/jose\r\n"
                                       "Connection: close\r\nContent-Length: "));
                        client.print(ok ? strlen(reply_) : 0U);
                        client.print(F("\r\n\r\n"));
                        if (ok) client.print(reply_);
                    }
                    client.stop(700U);
                    wipe(token_);
                    wipe(reply_);
                }
                delay(2);
            }
            server_.stop();
        }
        session_.close();
        WiFi.softAPdisconnect(true);
        return WiFi.mode(WIFI_OFF) && accepted;
    }

public:
    // Never send a candidate to the product's EEPROM journal before proving
    // it works. The AP and the normal Blinker lifecycle are never concurrent.
    static bool verifyStation(const WifiCredentialProfile& candidate) {
        Esp8266WifiStation station;
        const bool connected = connectStation(station, candidate);
        station.stop();
        return connected;
    }

    // The caller owns station.stop(). The same deadline covers SDK startup,
    // association, DHCP and the final readback of the actual station config.
    static bool connectStation(Esp8266WifiStation& station, const WifiCredentialProfile& candidate) {
        constexpr uint32_t timeout = 25000U;
        const uint32_t start = millis();
        if (candidate.credentialLength < 8 || candidate.credentialLength > 63 ||
            !station.start(candidate.networkConfig())) return false;
        while (uint32_t(millis() - start) < timeout) {
            if (WiFi.status() == WL_CONNECTED) {
                // Consume the same bounded verification as the product join.
                // A failed readback still closes this one-shot trial.
                station.poll();
                return station.state() == WifiStationState::Connected &&
                       uint32_t(millis() - start) < timeout;
            }
            delay(50);
        }
        return false;
    }

    static bool stationMatches(const WifiCredentialProfile& candidate) {
        return WiFi.status() == WL_CONNECTED && matchesStation(candidate) &&
               esp8266_wifi_detail::stationReady();
    }

private:
    // Core 3.1.2 can continue to connect when the SDK rejects a new station
    // configuration. Never persist an untested candidate on an older link.
    static bool matchesStation(const WifiCredentialProfile& candidate) {
        station_config current = {};
        const size_t ssid = candidate.ssidLength, password = candidate.credentialLength;
        const bool matches = ssid && ssid <= sizeof current.ssid &&
            password >= 8 && password < sizeof current.password &&
            wifi_station_get_config(&current) &&
            (ssid == sizeof current.ssid || current.ssid[ssid] == 0) &&
            current.password[password] == 0 &&
            !memcmp(current.ssid, candidate.ssid, ssid) &&
            constantTimeEqual(ByteView(current.password, password), ByteView(candidate.credential, password));
        wipe(current);
        return matches;
    }

    PlatformHardwareRandom random_;
    Exchange session_;
    WiFiServer server_;
    char token_[Exchange::maxToken] = {}, reply_[Exchange::maxToken] = {};

    size_t readPost(WiFiClient& client) {
        const uint32_t start = millis();
        return readSetupPost(token_, [&]() {
            while (client.connected() && uint32_t(millis() - start) < 2500U && session_.active(millis())) {
                const int c = client.read();
                if (c >= 0) return c;
                delay(1);
            }
            return -1;
        });
    }
};

}} // blinker::esp8266_setup
#endif
