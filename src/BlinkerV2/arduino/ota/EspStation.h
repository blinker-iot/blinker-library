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
    explicit EspStation(uint16_t port) : server_(port) {}
    bool online() const { return WiFi.status() == WL_CONNECTED; }

    bool listen() {
#if defined(ARDUINO_ARCH_ESP8266)
        stopAndDrain8266(server_);
#endif
        server_.begin();
#if defined(ARDUINO_ARCH_ESP8266)
        const bool listening = server_.status() != 0;
#else
        const bool listening = bool(server_);
#endif
        if (!listening) server_.stop();
        return listening;
    }
    bool accept() {
        if (!server_.hasClient()) return false;
        client_ = server_.accept();
        // The first connection consumes the window, even if already closed.
        stop();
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
#else
        client_.stop();
#endif
    }
    void stop() {
#if defined(ARDUINO_ARCH_ESP8266)
        stopAndDrain8266(server_);
#else
        if (server_) server_.stop();
#endif
    }

private:
    WiFiServer server_;
    WiFiClient client_;
};

} } } // namespace blinker::ota::detail

#endif
