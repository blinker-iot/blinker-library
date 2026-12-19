#pragma once
#include <string>
#include <vector>
#define PubSubClient UnoTestMqttBase
#include "../../../host/stubs/PubSubClient.h"
#undef PubSubClient

// Hold the bytes, not the Arduino adapter's borrowed topic or packet buffer.
class PubSubClient : public UnoTestMqttBase {
public:
    inline static PubSubClient* active = nullptr;
    std::string down;
    std::vector<std::vector<uint8_t>> packets;
    template <class T> explicit PubSubClient(T&) {}
    ~PubSubClient() { if (active == this) active = nullptr; }
    bool subscribe(const char* topic, uint8_t qos) {
        if (!UnoTestMqttBase::subscribe(topic, qos)) return false;
        down = topic;
        active = this;
        return true;
    }
    bool publish(const char* topic, const uint8_t* bytes, unsigned int n, bool retained) {
        if (!UnoTestMqttBase::publish(topic, bytes, n, retained)) return false;
        packets.emplace_back(bytes, bytes + n);
        return true;
    }
};
