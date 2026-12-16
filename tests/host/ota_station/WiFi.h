#pragma once
#include <stdint.h>
#include <stddef.h>
#include <memory>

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
static std::weak_ptr<uint8_t> pendingRx;

struct WiFiClient {
    // Model the lifetime of unread data, including copies of the client
    // returned by accept(). The probe itself never holds a strong reference.
    std::shared_ptr<uint8_t> unread;
    int fd() const { return -1; }
    void stop(int = 0) {
        if (unread) ++clientStops;
#if defined(ARDUINO_ARCH_ESP32)
        unread.reset(); // ESP8266 releases this on the last client unref.
#endif
    }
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
    WiFiClient accept() {
        clientWaiting = false;
        WiFiClient client;
        client.unread = std::make_shared<uint8_t>();
        pendingRx = client.unread;
        return client;
    }
    void stop() { listening = false; }
};
