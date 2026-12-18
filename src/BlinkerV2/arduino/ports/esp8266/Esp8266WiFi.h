#ifndef BLINKER_V2_ARDUINO_PORTS_ESP8266_WIFI_H
#define BLINKER_V2_ARDUINO_PORTS_ESP8266_WIFI_H

#if !defined(ARDUINO_ARCH_ESP8266)
#error "Esp8266WiFi requires an ESP8266 Arduino target"
#endif

#include <BlinkerV2/interface/IWifiStation.h>
#include <BlinkerV2/core/Sha256.h>

namespace blinker {

class Esp8266WifiStation final : public IWifiStation {
public:
    Esp8266WifiStation();
    ~Esp8266WifiStation() override { clearPending(); }

    Result start(const WifiNetworkConfig& config) override;
    void poll() override;
    WifiStationState state() const override { return state_; }
    ErrorCode lastError() const override { return lastError_; }
    void stop() override;

private:
    void clearPending();
    bool matchesPending() const;
    void fail(ErrorCode error);

    WifiStationState state_;
    ErrorCode lastError_;
    uint8_t pending_[kSha256Size];
};

} // namespace blinker

#include "Esp8266WiFi.ipp"

#endif
