#ifndef BLINKER_UNO_WIFI_PROVISIONING_RECEIVER_H
#define BLINKER_UNO_WIFI_PROVISIONING_RECEIVER_H

#include "UnoWifiProvisioningApplication.h"
#include "BleNoiseProvisioningChannel.h"
#include "BleLocalProvisioningEndpoint.h"
#include "../interface/IBleModeLink.h"

namespace blinker {

// One real Noise/record/application graph. It borrows the original access/WiFi
// stores and one radio; no cloud/Direct/LAN transport or credential copy exists.
// The product owns physical admission, normal/task stop and checked HCI close.
// This type NEVER resumes cloud or opens another window on a disconnect.
class UnoWifiProvisioningReceiver : private IUnoWifiSetupAdmission {
public:
    UnoWifiProvisioningReceiver(IBleModeLink& link,IClock& clock,IRandom& random,
        INoiseCryptoProvider& crypto,const DeviceInstanceId& instance,
        IDeviceAccessStore& access,UnoWifiWriteTarget wifi,IUnoWifiSetupAdmission& physical);
    ~UnoWifiProvisioningReceiver();
    // Timestamp is captured by the product at the original physical action,
    // never taken from a peer or recomputed at connection/application start.
    Result start(UnoWifiPurpose purpose,uint32_t physicalOpenedAtMillis);
    void poll(uint32_t budgetMicros);
    void stop();
    bool running()const{return running_;}
    bool requiresRecovery()const{return application_.requiresRecovery();}
    bool committed()const{return committed_;}
    ErrorCode lastError()const{return lastError_;}
private:
    uint32_t physicalOpenedAt() const override { return opened_; }
    Result validate(UnoWifiPurpose purpose)override;
    IBleModeLink& link_;IClock& clock_;IRandom& random_;IUnoWifiSetupAdmission& physical_;
    uint8_t rx_[kBleNoiseRecordSize],tx_[kBleNoiseRecordSize];
    uint8_t packet_[20],plaintext_[kBleNoiseMaxTransportPayloadSize];
    uint8_t operation_[8],response_[UnoWifiProvisioningApplication::maximumResponseSize];
    UnoWifiProvisioningApplication application_;
    BleNoiseProvisioningChannel channel_;
    BleLocalProvisioningEndpoint endpoint_;
    uint32_t opened_;
    UnoWifiPurpose purpose_;
    ErrorCode lastError_;
    bool used_,running_,committed_;
    UnoWifiProvisioningReceiver(const UnoWifiProvisioningReceiver&)=delete;
    UnoWifiProvisioningReceiver& operator=(const UnoWifiProvisioningReceiver&)=delete;
};
} // namespace blinker
#endif
