#include "UnoWifiProvisioningApplication.h"
#include "UnoWifiProfileStartup.h"
#include "../core/SecureMemory.h"
#include <string.h>

namespace blinker {
namespace uno_wifi_app_detail {
uint32_t read32(const uint8_t* p) {
    return (uint32_t(p[0])<<24U)|(uint32_t(p[1])<<16U)|(uint32_t(p[2])<<8U)|uint32_t(p[3]);
}
void put32(uint8_t* p,uint32_t n) { for(size_t i=0;i<4U;++i)p[i]=uint8_t(n>>(24U-8U*i)); }
bool nz(ByteView v,size_t size) {
    if(!v.data || v.size!=size)return false;
    uint8_t x=0;for(size_t i=0;i<size;++i)x|=v.data[i];return x!=0;
}
struct Credential {
    ControllerCredential value;
    ~Credential(){clearControllerCredential(value);}
};
struct Busy {
    bool& value;
    explicit Busy(bool& v):value(v){value=true;}
    ~Busy(){value=false;}
};
}
UnoWifiProvisioningApplication::UnoWifiProvisioningApplication(const DeviceInstanceId& instance,
    IRandom& random,IClock& clock,IDeviceAccessStore& access,UnoWifiWriteTarget wifi,
    IUnoWifiSetupAdmission& admission)
    :instance_(instance),random_(random),clock_(clock),access_(access),wifi_(wifi),admission_(admission),
    mailbox_(),locator_(),session_(),transcript_(),deviceNonce_(),admin_(),clientNonce_(),profileDigest_(),
    epoch_(0),version_(0),permissions_(0),opened_(0),sequence_(0),purpose_(UnoWifiPurpose::EmptyNetwork),
    writeError_(ErrorCode::Ok),used_(false),openedWindow_(false),hello_(false),secure_(false),
    deviceProofSent_(false),authorized_(false),busy_(false),writeAttempted_(false){}
UnoWifiProvisioningApplication::~UnoWifiProvisioningApplication(){endSession();}
Result UnoWifiProvisioningApplication::live()const{
    return openedWindow_ && clock_.monotonicMillis()-opened_<60000U ? Result::success():
        Result::failure(ErrorCode::StateConflict);
}
Result UnoWifiProvisioningApplication::root(ControllerCredential& credential,bool capture){
    if(!live())return Result::failure(ErrorCode::StateConflict);
    DeviceAccessAdminSelector selected;
    Result r=access_.loadAdminSelector(selected);
    if(r && !live())r=Result::failure(ErrorCode::StateConflict);
    if(r && !capture && (selected.accessEpoch!=epoch_ ||
        !constantTimeEqual(ByteView(selected.controllerId,16),ByteView(admin_,16))))
        r=Result::failure(ErrorCode::AuthenticationRequired);
    if(r)r=access_.loadActive(ByteView(selected.controllerId,16),
        ControllerCredentialDomain::PlatformAccess,selected.accessEpoch,credential);
    if(r)r=validateControllerCredential(credential);
    if(r && (credential.domain!=ControllerCredentialDomain::PlatformAccess ||
        credential.permissions!=kControllerPermissionAll ||
        credential.ownershipGeneration!=selected.accessEpoch ||
        !constantTimeEqual(credential.id(),ByteView(selected.controllerId,16)) ||
        (!capture && (credential.credentialVersion!=version_ || credential.permissions!=permissions_))))
        r=Result::failure(ErrorCode::AuthenticationRequired);
    if(r && capture){memcpy(admin_,selected.controllerId,16);epoch_=selected.accessEpoch;
        version_=credential.credentialVersion;permissions_=credential.permissions;}
    return r && !live()?Result::failure(ErrorCode::StateConflict):r;
}
Result UnoWifiProvisioningApplication::beginSession(ByteView locator){
    if(used_ || busy_)return Result::failure(ErrorCode::StateConflict);
    used_=true; // One attempt even when a root/random read fails.
    if(!isValidDeviceInstanceId(instance_) || !uno_wifi_app_detail::nz(locator,8))
        return Result::failure(ErrorCode::InvalidArgument);
    // A new carrier session must not restart the physical window. In
    // particular, root() rechecks this deadline after blocking storage reads.
    opened_=admission_.physicalOpenedAt();openedWindow_=true;
    uno_wifi_app_detail::Credential current;
    Result r=root(current.value,true);
    if(r)r=random_.fill(MutableByteSpan(session_,16));
    if(r)r=random_.fill(MutableByteSpan(deviceNonce_,16));
    if(r && (!uno_wifi_app_detail::nz(ByteView(session_,16),16) ||
        !uno_wifi_app_detail::nz(ByteView(deviceNonce_,16),16)))r=Result::failure(ErrorCode::InternalError);
    if(r)memcpy(locator_,locator.data,8);
    if(!r || !live()){endSession();return r?Result::failure(ErrorCode::StateConflict):r;}
    return r;
}
Result UnoWifiProvisioningApplication::secureSessionReady(ByteView transcript){
    if(!live() || !hello_ || secure_ || !uno_wifi_app_detail::nz(transcript,32))
        return Result::failure(ErrorCode::StateConflict);
    memcpy(transcript_,transcript.data,32);secure_=true;return Result::success();
}
void UnoWifiProvisioningApplication::endSession(){
    openedWindow_=false;authorized_=false;secure_=false;deviceProofSent_=false;mailbox_.cancel();
    secureZero(MutableByteSpan(locator_,sizeof(locator_)));
    secureZero(MutableByteSpan(session_,sizeof(session_)));
    secureZero(MutableByteSpan(transcript_,sizeof(transcript_)));
    secureZero(MutableByteSpan(deviceNonce_,sizeof(deviceNonce_)));
    secureZero(MutableByteSpan(clientNonce_,sizeof(clientNonce_)));
    secureZero(MutableByteSpan(profileDigest_,sizeof(profileDigest_)));
}
UnoWifiProofContext UnoWifiProvisioningApplication::context()const{
    UnoWifiProofContext c;c.instance=ByteView(instance_.bytes,16);c.session=ByteView(session_,16);
    c.locator=ByteView(locator_,8);c.transcript=ByteView(transcript_,32);c.controllerId=ByteView(admin_,16);
    c.clientNonce=ByteView(clientNonce_,16);c.deviceNonce=ByteView(deviceNonce_,16);
    c.profileDigest=ByteView(profileDigest_,32);c.epoch=epoch_;c.credentialVersion=version_;
    c.permissions=permissions_;c.purpose=purpose_;return c;
}
Result UnoWifiProvisioningApplication::validateWifiWrite(){
    if(!live() || !authorized_)return Result::failure(ErrorCode::AuthenticationRequired);
    Result r=admission_.validate(purpose_);
    uno_wifi_app_detail::Credential actual;
    if(r)r=root(actual.value,false);
    return r && !live()?Result::failure(ErrorCode::StateConflict):r;
}
Result UnoWifiProvisioningApplication::handle(ByteView req,MutableByteSpan workspace,
    MutableByteSpan out,ByteView& response){
    (void)workspace;response=ByteView();
    if(busy_)return Result::failure(ErrorCode::WouldBlock);
    if(!live())return reject(ErrorCode::StateConflict);
    uno_wifi_app_detail::Busy scoped(busy_);
    if(!req.data || req.size<6U || req.size>maximumRequestSize || req.data[0]!=1U ||
        !out.data || out.size<maximumResponseSize || sequence_==UINT32_MAX ||
        uno_wifi_app_detail::read32(req.data+2U)!=sequence_+1U)
        return reject(ErrorCode::InvalidEncoding);
    const uint8_t op=req.data[1];size_t size=6U;
    memcpy(out.data,req.data,6U);out.data[1]=uint8_t(op|0x80U);
    Result r=Result::success();
    if(op==1U && req.size==6U && !hello_ && !secure_){
        memcpy(out.data+6,instance_.bytes,16);memcpy(out.data+22,session_,16);
        memcpy(out.data+38,locator_,8);memcpy(out.data+46,admin_,16);
        uno_wifi_app_detail::put32(out.data+62,epoch_);uno_wifi_app_detail::put32(out.data+66,version_);
        uno_wifi_app_detail::put32(out.data+70,permissions_);memcpy(out.data+74,deviceNonce_,16);
        hello_=true;size=90U;
    }else if(op==2U && req.size==23U && secure_ && !deviceProofSent_ && sequence_==1U){
        purpose_=static_cast<UnoWifiPurpose>(req.data[6]);
        if(purpose_!=UnoWifiPurpose::EmptyNetwork && purpose_!=UnoWifiPurpose::ReplaceNetwork)
            return reject(ErrorCode::InvalidArgument);
        memcpy(clientNonce_,req.data+7,16);
        r=admission_.validate(purpose_);
        uno_wifi_app_detail::Credential actual;
        if(r)r=root(actual.value,false);
        if(r)r=computeUnoWifiAdminProof(actual.value.authenticationSecret(),context(),UnoWifiProofRole::Device,
            MutableByteSpan(out.data+6,32));
        if(r && live()){deviceProofSent_=true;size=38U;}
        else if(r)r=Result::failure(ErrorCode::StateConflict);
    }else if(op==3U && req.size==70U && secure_ && deviceProofSent_ && !authorized_ && sequence_==2U){
        memcpy(profileDigest_,req.data+6,32);
        r=admission_.validate(purpose_);
        uno_wifi_app_detail::Credential actual;uint8_t proof[32]={};
        if(r)r=root(actual.value,false);
        if(r)r=computeUnoWifiAdminProof(actual.value.authenticationSecret(),context(),UnoWifiProofRole::App,
            MutableByteSpan(proof,32));
        if(r && !constantTimeEqual(ByteView(proof,32),req.subspan(38,32)))
            r=Result::failure(ErrorCode::AuthenticationRequired);
        secureZero(MutableByteSpan(proof,32));
        if(r && live())authorized_=true;
        else if(r)r=Result::failure(ErrorCode::StateConflict);
    }else if(op==4U && req.size>=10U && authorized_ && sequence_==3U){
        const size_t ssid=req.data[8],password=req.data[9];
        if(req.data[7]>1U || req.size!=10U+ssid+password)
            return reject(ErrorCode::InvalidEncoding);
        WifiNetworkConfig config;config.authentication=static_cast<WifiAuthentication>(req.data[6]);
        config.hidden=req.data[7]!=0;config.ssid=req.subspan(10,ssid);config.credential=req.subspan(10+ssid,password);
        uint8_t hash[32]={};r=unoWifiProfileDigest(config,MutableByteSpan(hash,32));
        if(r && !constantTimeEqual(ByteView(hash,32),ByteView(profileDigest_,32)))
            r=Result::failure(ErrorCode::AuthenticationRequired);
        secureZero(MutableByteSpan(hash,32));
        if(r)r=validateUnoWifiStationProfile(config);
        if(r)r=validateWifiWrite();
        if(r)r=mailbox_.stage(1U,config);
    }else if(op==5U && req.size==6U && authorized_ && sequence_==4U){
        r=validateWifiWrite();if(r)r=mailbox_.apply(1U);
        if(r){out.data[6]=static_cast<uint8_t>(InitialCloudWifiOnlyState::Pending);size=7U;}
    }else if(op==6U && req.size==6U && authorized_ && sequence_>=5U){
        uno_wifi_app_detail::Credential actual;r=root(actual.value,false);
        if(r){out.data[6]=static_cast<uint8_t>(mailbox_.status(1U));
            out.data[7]=writeError_==ErrorCode::Ok ? 0U : 1U;size=8U;}
    }else r=Result::failure(ErrorCode::StateConflict);
    if(r && live()){++sequence_;response=ByteView(out.data,size);return r;}
    endSession();return r?Result::failure(ErrorCode::StateConflict):r;
}
Result UnoWifiProvisioningApplication::prepareReplacement(const WifiNetworkConfig& next) {
    if (purpose_ != UnoWifiPurpose::ReplaceNetwork || !wifi_.journal_) return Result::success();
    WifiCredentialStore& store = *wifi_.journal_;
    const uint32_t generation = store.activeGeneration();
    // No predecessor on the first generation. Leave exhaustion and exact
    // retries at UINT32_MAX to the journal's normal commit rules.
    if (generation <= 1U || generation == UINT32_MAX) return Result::success();

    Result r = validateUnoWifiStationProfile(next);
    if (r) r = validateWifiWrite();
    if (!r) return r;
    WifiCredentialProfile profile;
    r = store.load(profile);
    const WifiNetworkConfig active = profile.networkConfig();
    const bool different = r && !profile.confirmed() &&
        (active.authentication != next.authentication || active.hidden != next.hidden ||
         !constantTimeEqual(active.ssid, next.ssid) ||
         !constantTimeEqual(active.credential, next.credential));
    clearWifiCredentialProfile(profile);
    if (!different) return r;

    // A is confirmed and B was selected but never associated. Preserve A
    // before reusing B's slot. A failed rollback must stop the transaction.
    r = store.loadPrevious(profile);
    const bool restore = r && profile.confirmed();
    clearWifiCredentialProfile(profile);
    if (!restore) return r;
    r = validateWifiWrite();
    return r ? store.rollbackToPrevious() : r;
}

void UnoWifiProvisioningApplication::poll(){
    if(busy_ || !openedWindow_)return;
    if(!live()){endSession();return;}
    if(mailbox_.status(1U)!=InitialCloudWifiOnlyState::Pending)return;
    uno_wifi_app_detail::Busy scoped(busy_);
    WifiCredentialProfile profile;
    if(!mailbox_.take(profile))return;
    // Validation failure is terminal as well. No retry and no identity/task write.
    writeAttempted_=true;
    Result r=prepareReplacement(profile.networkConfig());
    // Recheck the physical window and administrator even after a successful
    // selector rollback. Never confirm a candidate in the setup owner.
    if(r)r=commitInitialCloudWifiOnly(profile,*this,wifi_.sink_);
    else clearWifiCredentialProfile(profile);
    writeError_=r.code();mailbox_.finish(r);
}
} // namespace blinker
