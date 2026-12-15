#include "UnoWifiProvisioningReceiver.h"
#include "../core/SecureMemory.h"

namespace blinker {
UnoWifiProvisioningReceiver::UnoWifiProvisioningReceiver(IBleModeLink& link,IClock& clock,
    IRandom& random,INoiseCryptoProvider& crypto,const DeviceInstanceId& instance,
    IDeviceAccessStore& access,IWifiCredentialSink& wifi,IUnoWifiSetupAdmission& physical)
    :link_(link),clock_(clock),random_(random),physical_(physical),rx_(),tx_(),packet_(),
    plaintext_(),operation_(),response_(),application_(instance,random,clock,access,wifi,*this),
    channel_(link,clock,crypto,random,MutableByteSpan(rx_,sizeof(rx_)),MutableByteSpan(tx_,sizeof(tx_)),
        MutableByteSpan(packet_,sizeof(packet_)),MutableByteSpan(plaintext_,sizeof(plaintext_))),
    endpoint_(channel_,application_,MutableByteSpan(operation_,sizeof(operation_)),
        MutableByteSpan(response_,sizeof(response_))),opened_(0),purpose_(UnoWifiPurpose::EmptyNetwork),
    lastError_(ErrorCode::Ok),used_(false),running_(false),committed_(false){}
UnoWifiProvisioningReceiver::~UnoWifiProvisioningReceiver(){stop();}
Result UnoWifiProvisioningReceiver::validate(UnoWifiPurpose purpose){
    if(!running_ || purpose!=purpose_ || clock_.monotonicMillis()-opened_>=60000U)
        return Result::failure(ErrorCode::StateConflict);
    Result r=physical_.validate(purpose);
    return r && clock_.monotonicMillis()-opened_>=60000U?
        Result::failure(ErrorCode::StateConflict):r;
}
Result UnoWifiProvisioningReceiver::start(UnoWifiPurpose purpose,uint32_t physicalOpenedAtMillis){
    if(used_)return Result::failure(ErrorCode::StateConflict);
    used_=true;opened_=physicalOpenedAtMillis;purpose_=purpose;running_=true;
    Result r=validate(purpose);
    uint8_t locator[8]={};
    if(r)r=random_.fill(MutableByteSpan(locator,sizeof(locator)));
    const ble::ModeProfile profile=ble::makeUnoWifiAdminModeProfile(ByteView(locator,sizeof(locator)));
    if(r)r=ble::validateModeProfile(profile);
    if(r)r=link_.configureBleProfile(profile);
    if(r)r=channel_.arm(ByteView());
    if(r)r=application_.beginSession(ByteView(locator,sizeof(locator)));
    secureZero(MutableByteSpan(locator,sizeof(locator)));
    if(r)r=endpoint_.start();
    if(r)r=validate(purpose);
    if(!r){lastError_=r.code();stop();}
    return r;
}
void UnoWifiProvisioningReceiver::poll(uint32_t budgetMicros){
    if(!running_)return;
    // The purpose baseline may legitimately no longer be empty after commit.
    // Original physical deadline still applies; Product::stop is its revoke path.
    Result r=committed_ ? (clock_.monotonicMillis()-opened_<60000U ? Result::success():
        Result::failure(ErrorCode::StateConflict)) : validate(purpose_);
    if(!r){lastError_=r.code();stop();return;}
    endpoint_.poll(budgetMicros);
    if(endpoint_.recoveryRequired()){
        lastError_=endpoint_.lastError();stop();return;
    }
    // Native callbacks have returned before the synchronous credential commit.
    application_.poll();
    committed_=committed_ || application_.committed();
    if(application_.requiresRecovery())lastError_=ErrorCode::StateConflict;
}
void UnoWifiProvisioningReceiver::stop(){
    if(!running_)return;
    running_=false;committed_=committed_ || application_.committed();endpoint_.stop();
    // Void radio stop is NOT a positive HCI-close receipt. Product must consult
    // its matched typed-HCI close/fault state before resuming normal traffic.
}
} // namespace blinker
