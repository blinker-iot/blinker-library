#ifndef BLINKER_UNO_WIFI_PROVISIONING_APPLICATION_H
#define BLINKER_UNO_WIFI_PROVISIONING_APPLICATION_H

#include "UnoWifiAdminProof.h"
#include "InitialCloudWifiOnly.h"
#include "../interface/ILocalProvisioningApplication.h"
#include "../interface/IDeviceAccessStore.h"
#include "../interface/IClock.h"
#include "../interface/IRandom.h"

namespace blinker {

// Product-owned physical admission and task/network-purpose fence. No default
// implementation: neither a public locator nor a successful NN handshake opens it.
class IUnoWifiSetupAdmission {
public:
    virtual ~IUnoWifiSetupAdmission() {}
    // Original physical action, on the same monotonic clock as the application.
    // Enrollment, transport startup and administrator reads share its budget.
    virtual uint32_t physicalOpenedAt() const = 0;
    virtual Result validate(UnoWifiPurpose purpose) = 0;
};

// Preserve the concrete journal through both UNO carriers. A plain sink
// remains usable for ports that do not expose a two-slot credential store.
class UnoWifiWriteTarget {
public:
    UnoWifiWriteTarget(WifiCredentialStore& store) : sink_(store), journal_(&store) {}
    UnoWifiWriteTarget(IWifiCredentialSink& sink) : sink_(sink), journal_(nullptr) {}
private:
    friend class UnoWifiProvisioningApplication;
    IWifiCredentialSink& sink_;
    WifiCredentialStore* journal_;
};

// One physical setup window per object, max 60s including handshake/persistence.
// Product may destroy it only after retiring the endpoint and its callbacks.
// A fresh object is NOT recovery permission after an unresolved storage write.
class UnoWifiProvisioningApplication final : public ILocalProvisioningApplication,
    private IInitialCloudWifiWriteGuard {
public:
    enum : size_t { maximumRequestSize=106U, maximumResponseSize=90U };
    UnoWifiProvisioningApplication(const DeviceInstanceId& instance, IRandom& random,
        IClock& clock, IDeviceAccessStore& access, UnoWifiWriteTarget wifi,
        IUnoWifiSetupAdmission& admission);
    ~UnoWifiProvisioningApplication() override;
    Result beginSession(ByteView locator) override;
    Result secureSessionReady(ByteView transcript) override;
    void endSession() override;
    Result handle(ByteView request, MutableByteSpan workspace,
        MutableByteSpan output, ByteView& response) override;
    // Loop-owner only, never invoked from the BLE callback. Queue ACK != commit.
    void poll();
    bool requiresRecovery() const { return writeAttempted_ && writeError_ != ErrorCode::Ok; }
    bool committed() const { return mailbox_.status(1U)==InitialCloudWifiOnlyState::Committed; }
private:
    Result live() const;
    Result reject(ErrorCode error) { endSession(); return Result::failure(error); }
    Result root(ControllerCredential& credential, bool capture);
    Result validateWifiWrite() override;
    Result prepareReplacement(const WifiNetworkConfig& next);
    UnoWifiProofContext context() const;
    const DeviceInstanceId& instance_;
    IRandom& random_; IClock& clock_; IDeviceAccessStore& access_;
    UnoWifiWriteTarget wifi_; IUnoWifiSetupAdmission& admission_;
    InitialCloudWifiOnly mailbox_;
    uint8_t locator_[8], session_[16], transcript_[32], deviceNonce_[16];
    uint8_t admin_[16], clientNonce_[16], profileDigest_[32];
    uint32_t epoch_, version_, permissions_, opened_, sequence_;
    UnoWifiPurpose purpose_;
    ErrorCode writeError_;
    bool used_, openedWindow_, hello_, secure_, deviceProofSent_, authorized_, busy_, writeAttempted_;
};
} // namespace blinker
#endif
