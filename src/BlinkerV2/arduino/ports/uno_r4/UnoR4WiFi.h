#ifndef BLINKER_V2_ARDUINO_PORTS_UNO_R4_WIFI_H
#define BLINKER_V2_ARDUINO_PORTS_UNO_R4_WIFI_H

#if !defined(ARDUINO_ARCH_RENESAS_UNO) && !defined(ARDUINO_ARCH_RENESAS)
#error "UnoR4WiFi requires a Renesas Arduino target"
#endif

#include <BlinkerV2/interface/IWifiStation.h>
#include <BlinkerV2/provisioning/WifiCredential.h>

#if (defined(BLINKER_INTERNAL_R4_UNO_WIFI_ADMIN) && BLINKER_INTERNAL_R4_UNO_WIFI_ADMIN) || (defined(BLINKER_INTERNAL_R4_UNO_SECURE_CARRIER) && BLINKER_INTERNAL_R4_UNO_SECURE_CARRIER)
#define BLINKER_UNO_R4_CHECK_ASSOCIATION 1
#endif

namespace blinker {

class RenesasUnoWifiStation final : public IWifiStation {
public:
    RenesasUnoWifiStation();
#if defined(BLINKER_UNO_R4_CHECK_ASSOCIATION)
    ~RenesasUnoWifiStation() override { clearAssociation(); }
#endif

    Result start(const WifiNetworkConfig& config) override;
    void poll() override;
    WifiStationState state() const override { return state_; }
    ErrorCode lastError() const override { return lastError_; }
    void stop() override;

private:
    void fail(ErrorCode error);

    WifiStationState state_;
    ErrorCode lastError_;
#if defined(BLINKER_UNO_R4_CHECK_ASSOCIATION)
    enum class Check : uint8_t { Disconnecting, StartPending, Status, Ssid, Recheck };
    Check check_ = Check::Status;
    uint32_t deferredAt_ = 0U;
    char pendingSsid_[kWifiSsidMaxSize + 1U] = {};
    char pendingCredential_[kWifiCredentialMaxSize + 1U] = {};
    void clearAssociation();
#endif
};

} // namespace blinker

#include "UnoR4WiFi.ipp"
#undef BLINKER_UNO_R4_CHECK_ASSOCIATION

#endif
