#ifndef BLINKER_UNO_R4_SIGNED_ENROLLMENT_STAGE_H
#define BLINKER_UNO_R4_SIGNED_ENROLLMENT_STAGE_H
#include <BlinkerV2/provisioning/BleEnrollmentApplication.h>
#include <BlinkerV2/provisioning/BleLocalProvisioningEndpoint.h>
#include <BlinkerV2/arduino/config/PortableServerKeys.h>
#include <BlinkerV2/core/SecureMemory.h>
#include <BlinkerV2/interface/IBleModeLink.h>
#include "../../ports/arduino/PortableCrypto.h"
#include <BlinkerV2/provisioning/BleEnrollmentCompletionLatch.h>
namespace blinker { namespace integration { namespace official_detail {
// Original first-Admin application and real signature verifier, not a fixture
// Admin installer. Only constructed after loadAccessEpoch returned NotFound.
class RenesasUnoSignedEnrollmentStage {
public:
    RenesasUnoSignedEnrollmentStage(IBleModeLink& link,IClock& clock,IRandom& random,
        ArduinoCryptoProvider& crypto,const DeviceInstanceId& instance,IDeviceAccessStore& access)
        :link_(link),clock_(clock),random_(random),signature_(crypto,official::serverSigningKeys,
        official::serverSigningKeysCount),grant_(signature_),rx_(),tx_(),packet_(),plain_(),operation_(),response_(),
        app_(instance,random,clock,grant_,access,config()),channel_(link,clock,crypto,random,
        MutableByteSpan(rx_,sizeof(rx_)),MutableByteSpan(tx_,sizeof(tx_)),MutableByteSpan(packet_,sizeof(packet_)),
        MutableByteSpan(plain_,sizeof(plain_))),completion_(app_,access,&sent,this),endpoint_(channel_,completion_,MutableByteSpan(operation_,sizeof(operation_)),
        MutableByteSpan(response_,sizeof(response_))),opened_(0),running_(false),enrolled_(false),error_(ErrorCode::Ok){}
    ~RenesasUnoSignedEnrollmentStage(){stop();}
    Result start(uint32_t physicalOpenedAt){
        opened_=physicalOpenedAt;
        if(clock_.monotonicMillis()-opened_>=60000U)return Result::failure(ErrorCode::StateConflict);
        uint8_t locator[8]={};Result r=random_.fill(MutableByteSpan(locator,8));
        if(r)r=link_.configureBleProfile(ble::makeProvisioningModeProfile(ByteView(locator,8),false));
        if(r)r=channel_.arm(ByteView());if(r)r=completion_.beginSession(ByteView(locator,8));
        secureZero(MutableByteSpan(locator,8));
        if(r && clock_.monotonicMillis()-opened_>=60000U)r=Result::failure(ErrorCode::StateConflict);
        if(r)r=endpoint_.start();
        if(r && clock_.monotonicMillis()-opened_>=60000U){endpoint_.stop();r=Result::failure(ErrorCode::StateConflict);}
        running_=r.ok();if(!r)error_=r.code();return r;
    }
    void poll(uint32_t budget){
        if(!running_)return;
        if(clock_.monotonicMillis()-opened_>=60000U){error_=ErrorCode::StateConflict;stop();return;}
        endpoint_.poll(budget);
        completion_.observe(endpoint_.responsePending(),endpoint_.recoveryRequired());
        enrolled_=enrolled_ || completion_.settled();
        if(enrolled_){stop();return;} // Retire proactively once the real TX record settles.
        if(endpoint_.recoveryRequired()){error_=endpoint_.lastError();stop();}
    }
    void stop(){completion_.observe(endpoint_.responsePending(),true);
        enrolled_=enrolled_ || completion_.settled();
        endpoint_.stop();running_=false;}
    bool running()const{return running_;}bool enrolled()const{return enrolled_;}
    ErrorCode error()const{return error_;}
    bool requiresRecovery()const{return completion_.requiresRecovery();}
    Result verifyInstalledRoot(){return completion_.verifyInstalledRoot();}
private:
    static uint32_t sent(void* p){return static_cast<RenesasUnoSignedEnrollmentStage*>(p)->channel_.sentRecordCount();}
    static BleEnrollmentApplicationConfig config(){BleEnrollmentApplicationConfig c;
        c.serverKeyId=official::serverSigningKeysCount?official::serverSigningKeys[0].keyId:0U;
        c.signatureAlgorithm=ServerSignatureAlgorithm::Ed25519;return c;}
    IBleModeLink& link_;IClock& clock_;IRandom& random_;
    Ed25519ServerKeyRingVerifier signature_;BleEnrollmentGrantVerifier grant_;
    uint8_t rx_[kBleNoiseRecordSize],tx_[kBleNoiseRecordSize],packet_[20],plain_[kBleNoiseMaxTransportPayloadSize];
    uint8_t operation_[kBleEnrollmentWorkspaceSize],response_[kBleEnrollmentResponseMaxEncodedSize];
    BleEnrollmentApplication app_;BleNoiseProvisioningChannel channel_;
    BleEnrollmentCompletionLatch completion_;BleLocalProvisioningEndpoint endpoint_;
    uint32_t opened_;bool running_,enrolled_;ErrorCode error_;
};
}}}
#endif
