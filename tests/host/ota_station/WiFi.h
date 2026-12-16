#pragma once
#include <stdint.h>
#include <stddef.h>

// Minimal Arduino surface used by the real EspStation transport.
enum { WIFI_STA = 1, WIFI_AP_STA = 3, WL_CONNECTED = 4 };
struct IPAddress {
    uint32_t value;
    IPAddress(uint32_t ip = 0) : value(ip) {}
    operator uint32_t() const { return value; }
    bool operator==(const IPAddress& other) const { return value == other.value; }
};
struct Radio {
    int mode = WIFI_STA;
    int statusCode = WL_CONNECTED;
    uint32_t ip = 0;
    int getMode() const { return mode; }
    int status() const { return statusCode; }
    IPAddress localIP() const { return ip; }
};
static Radio WiFi;
static bool clientWaiting, failBind, changeDuringBind;
static int opens, clientStops;
static uint32_t bound;
static uint16_t boundPort;

struct WiFiClient {
    int fd() const { return -1; }
    void stop(int = 0) { ++clientStops; }
    int availableForWrite() const { return 0; }
    void setSync(bool) {}
    void setTimeout(int) {}
    void write(const uint8_t*, size_t) {}
};
struct WiFiServer {
    IPAddress ip;
    uint16_t port;
    bool listening;
    explicit WiFiServer(uint16_t p) : ip(), port(p), listening(false) {}
    WiFiServer(IPAddress a, uint16_t p) : ip(a), port(p), listening(false) {}
    void begin() {
        ++opens;
        bound = ip;
        boundPort = port;
        if (changeDuringBind) ++WiFi.ip;
        listening = !failBind;
    }
    int status() const { return listening ? 1 : 0; }
    explicit operator bool() const { return listening; }
    bool hasClient() const { return clientWaiting; }
    WiFiClient accept() { clientWaiting = false; return WiFiClient(); }
    void stop() { listening = false; }
};
