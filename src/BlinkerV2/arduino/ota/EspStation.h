#ifndef BLINKER_ARDUINO_OTA_ESP_STATION_H
#define BLINKER_ARDUINO_OTA_ESP_STATION_H
#include "EspOtaSafety.h"
#include <string.h>

#if defined(ARDUINO_ARCH_ESP8266)
#include <ESP8266WiFi.h>
#elif defined(ARDUINO_ARCH_ESP32)
#include <WiFi.h>
#include <lwip/sockets.h>
#endif

namespace blinker { namespace ota { namespace detail {

class EspStation {
public:
    explicit EspStation(uint16_t port) : port_(port), server_(port) {}
    bool online() const {
        // WL_CONNECTED is also true while a provisioning AP is active.
        // Do not transfer an existing window to a new DHCP address.
        return WiFi.getMode() == WIFI_STA && WiFi.status() == WL_CONNECTED &&
               usableAddress(WiFi.localIP());
    }

    bool listen() {
        if (!online()) return false;
        const IPAddress station = WiFi.localIP();
        if (!usableAddress(station)) return false;
#if defined(ARDUINO_ARCH_ESP8266)
        stopAndDrain8266(server_);
#endif
        // Both instances are closed here. Never copy an open server handle.
        server_ = WiFiServer(station, port_);
        address_ = station;
        server_.begin();
#if defined(ARDUINO_ARCH_ESP8266)
        const bool listening = server_.status() != 0;
#else
        const bool listening = bool(server_);
#endif
        if (!listening || !online()) {
            if (!listening) server_.stop();
            stop();
            return false;
        }
        return true;
    }
    bool accept() {
        if (!server_.hasClient()) return false;
        client_ = server_.accept();
        // The first connection consumes the window, even if already closed.
        stopListener();
        return true;
    }
    WiFiClient& client() { return client_; }

    // Best effort only. A slow or dead peer must not hold the product loop in
    // the default socket write retries or the ESP8266 multi-second flush.
    void reply(const char* text) {
        const size_t length = strlen(text);
#if defined(ARDUINO_ARCH_ESP8266)
        if (client_.availableForWrite() < int(length)) return;
        client_.setSync(false);
        client_.setTimeout(1);
        (void)client_.write(reinterpret_cast<const uint8_t*>(text), length);
#else
        if (client_.fd() >= 0) (void)::send(client_.fd(), text, length, MSG_DONTWAIT);
#endif
    }
    void closeClient() {
#if defined(ARDUINO_ARCH_ESP8266)
        (void)client_.stop(1);
        // Core 3.1.2 closes the PCB in stop(), but only the last unref()
        // discards unread pbufs. Don't keep them until the next OTA window.
        client_ = WiFiClient();
#else
        client_.stop();
#endif
    }
    void stop() {
        stopListener();
        address_ = IPAddress();
    }

private:
    bool usableAddress(const IPAddress& ip) const {
        return uint32_t(ip) != 0 && uint32_t(ip) != 0xffffffffU &&
               (uint32_t(address_) == 0 || ip == address_);
    }
    void stopListener() {
#if defined(ARDUINO_ARCH_ESP8266)
        stopAndDrain8266(server_);
#else
        if (server_) server_.stop();
#endif
    }

    const uint16_t port_;
    IPAddress address_;
    WiFiServer server_;
    WiFiClient client_;
};

} } } // namespace blinker::ota::detail

#endif
