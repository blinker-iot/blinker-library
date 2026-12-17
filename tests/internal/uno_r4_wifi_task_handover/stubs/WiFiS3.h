#pragma once
#include <IPAddress.h>
#include "../../../host/stubs/renesas_wifi/WiFiS3.h"

// No HTTP or MQTT connection can succeed in the station tests.
class WiFiClient {
public:
    virtual int connect(IPAddress, uint16_t) { return 0; }
    virtual int connect(const char*, uint16_t) { return 0; }
    virtual size_t write(uint8_t) { return 0; }
    virtual size_t write(const uint8_t*, size_t) { return 0; }
    virtual int available() { return 0; }
    virtual int read() { return -1; }
    virtual int read(uint8_t*, size_t) { return -1; }
    virtual int peek() { return -1; }
    virtual void flush() {}
    virtual void stop() {}
    virtual uint8_t connected() { return 0; }
    virtual operator bool() { return false; }
    virtual IPAddress remoteIP() { return IPAddress(); }
    virtual uint16_t remotePort() { return 0; }
};
