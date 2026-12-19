#pragma once
#include <IPAddress.h>
#include "../../../host/stubs/renesas_wifi/WiFiS3.h"
#include <string>

// No socket. Only the sketch clock case opts in to an in-memory exchange.
class WiFiClient {
public:
    inline static bool simulateHttp = false;
    inline static WiFiClient* pending = nullptr;
    std::string request, reply;
    size_t cursor = 0;

    virtual int connect(IPAddress, uint16_t) { return 0; }
    virtual int connect(const char*, uint16_t) {
        if (!simulateHttp || pending) return 0;
        pending = this;
        request.clear();
        reply.clear();
        cursor = 0;
        return 1;
    }
    virtual size_t write(uint8_t) { return 0; }
    virtual size_t write(const uint8_t* bytes, size_t n) {
        if (!connected()) return 0;
        request.append(reinterpret_cast<const char*>(bytes), n);
        return n;
    }
    virtual int available() { return connected() ? static_cast<int>(reply.size() - cursor) : 0; }
    virtual int read() {
        return available() ? static_cast<unsigned char>(reply[cursor++]) : -1;
    }
    virtual int read(uint8_t*, size_t) { return -1; }
    virtual int peek() { return -1; }
    virtual void flush() {}
    virtual void stop() { if (pending == this) pending = nullptr; }
    virtual uint8_t connected() { return pending == this; }
    virtual operator bool() { return false; }
    virtual IPAddress remoteIP() { return IPAddress(); }
    virtual uint16_t remotePort() { return 0; }
};
