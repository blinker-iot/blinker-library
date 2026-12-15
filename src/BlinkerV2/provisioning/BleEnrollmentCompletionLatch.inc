#include "BleEnrollmentCompletionLatch.h"
#include "../core/SecureMemory.h"
#include <string.h>
namespace blinker {
Result BleEnrollmentCompletionLatch::handle(ByteView request,MutableByteSpan workspace,
    MutableByteSpan output,ByteView& response){
    if(counter_==nullptr || recovery_)return Result::failure(ErrorCode::StateConflict);
    const uint32_t before=counter_(context_);
    const Result r=app_.handle(request,workspace,output,response);
    if(!r || app_.state()!=BleEnrollmentApplicationState::Enrolled)return r;
    BleEnrollmentRequest decoded;BleEnrollmentGrant grant;
    Result parsed=decodeBleEnrollmentRequest(request,decoded);
    if(parsed && decoded.type!=BleEnrollmentMessageType::EnrollRequest)return r;
    if(parsed)parsed=decodeBleEnrollmentGrant(decoded.grant,grant);
    if(!parsed || grant.controllerId.size!=16U || grant.controllerSecretDigest.size!=32U ||
        grant.controllerPermissions!=kControllerPermissionAll || before==UINT32_MAX){
        recovery_=true;return Result::failure(ErrorCode::StateConflict);
    }
    if(!installed_){
        memcpy(admin_,grant.controllerId.data,16);memcpy(digest_,grant.controllerSecretDigest.data,32);
        epoch_=grant.accessEpoch;floor_=before;installed_=true;
    }else if(epoch_!=grant.accessEpoch || !constantTimeEqual(ByteView(admin_,16),grant.controllerId) ||
        !constantTimeEqual(ByteView(digest_,32),grant.controllerSecretDigest)){
        recovery_=true;return Result::failure(ErrorCode::StateConflict);
    }
    return r;
}
void BleEnrollmentCompletionLatch::observe(bool pendingResponse,bool retired){
    if(recovery_ || !installed_)return;
    if(!pendingResponse && counter_!=nullptr && counter_(context_)>floor_)settled_=true;
    if(retired && !settled_)recovery_=true;
}
Result BleEnrollmentCompletionLatch::verifyInstalledRoot(){
    if(!installed_ || !settled_ || recovery_)return Result::failure(ErrorCode::StateConflict);
    DeviceAccessAdminSelector selector;ControllerCredential credential;
    Result r=access_.loadAdminSelector(selector);
    if(r && (selector.accessEpoch!=epoch_ || !constantTimeEqual(ByteView(selector.controllerId,16),ByteView(admin_,16))))
        r=Result::failure(ErrorCode::AuthenticationRequired);
    if(r)r=access_.loadActive(ByteView(admin_,16),ControllerCredentialDomain::PlatformAccess,epoch_,credential);
    if(r)r=validateControllerCredential(credential);
    if(r && (credential.credentialVersion!=1U || credential.ownershipGeneration!=epoch_ ||
        credential.domain!=ControllerCredentialDomain::PlatformAccess || credential.permissions!=kControllerPermissionAll ||
        !constantTimeEqual(credential.id(),ByteView(admin_,16))))r=Result::failure(ErrorCode::AuthenticationRequired);
    uint8_t actual[32]={};
    if(r)r=sha256(credential.authenticationSecret(),MutableByteSpan(actual,32));
    if(r && !constantTimeEqual(ByteView(actual,32),ByteView(digest_,32)))r=Result::failure(ErrorCode::AuthenticationRequired);
    clearControllerCredential(credential);secureZero(MutableByteSpan(actual,32));
    if(!r)recovery_=true;
    return r;
}
}
