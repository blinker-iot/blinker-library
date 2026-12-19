#ifndef BLINKER_UNO_R4_WIFI_ADMIN_EXTENSION_H
#define BLINKER_UNO_R4_WIFI_ADMIN_EXTENSION_H

#include "../../ports/arduino/ArduinoBleLink.h"
#include "../../ports/arduino/PortableCrypto.h"
#include "../../ports/uno_r4/UnoR4ModemBleLink.h"
#include <BlinkerV2/provisioning/UnoWifiProvisioningReceiver.h>
#include <BlinkerV2/identity/DeviceAccessStore.h>
#include <utility/HCIVirtualTransportAT.h>
#include "UnoR4SignedEnrollmentStage.h"
#include <type_traits>
#include <new>
#include <BlinkerV2/runtime/UnoPhysicalSetupButton.h>
#if defined(BLINKER_UNO_WIFI_SETUP_BUTTON_PIN) && (BLINKER_UNO_WIFI_SETUP_BUTTON_PIN < 0 || BLINKER_UNO_WIFI_SETUP_BUTTON_PIN >= 20)
#error "UNO setup button requires an explicitly assigned free digital input"
#endif

#if !BLINKER_UNO_BOUNDED_MODEM || !BLINKER_UNO_BOUNDED_HCI || BLINKER_UNO_BOUNDED_HCI_API_VERSION != 1
#error "UNO local Admin setup requires matching protected Core/ArduinoBLE HCI API v1"
#endif

namespace blinker { namespace integration { namespace official_detail {

// Internal explicit composition; not a new public network/Direct permission.
// Base is the original task extension (or original no-task extension). Storage,
// instance, cloud, authority, task engine and Client remain the original graph.
template<typename Stack,typename Base>
class RenesasUnoWifiAdminExtension : public Base, private IUnoWifiSetupAdmission {
    class Lifecycle final : public IProductLifecycle {
    public:
        explicit Lifecycle(RenesasUnoWifiAdminExtension& owner):owner_(owner){}
        Result attach(Client& c)override{return owner_.normal_.attach(c);}
        Result attachTime(Client& c,ITimeSync& t)override{return owner_.normal_.attachTime(c,t);}
        Result start()override{return owner_.startNormal();}
        void stop()override{owner_.stopAll();}
        void poll(uint32_t n)override{owner_.poll(n);}
        bool hasPendingStop()const override{return owner_.normal_.hasPendingStop();}
        ProductLifecycleStatus status()const override{
            if(owner_.recovery_)return ProductLifecycleStatus(ProductLifecycleState::Fault,ErrorCode::StateConflict);
            if(owner_.setup_)return ProductLifecycleStatus(ProductLifecycleState::Provisioning);
            return owner_.normal_.status();
        }
        ProductCapabilities capabilities()const override{return ProductCapabilities(
            owner_.normal_.capabilities().flags | (owner_.setupConfigured()?ProductCapabilityBleSetup:0U));}
    private: RenesasUnoWifiAdminExtension& owner_;
    };
public:
    RenesasUnoWifiAdminExtension(Stack& stack,IProductLifecycle& wifi)
        :Base(stack,wifi),stack_(stack),normal_(Base::lifecycle(wifi)),access_(stack.platform().storage().deviceAccessBlob()),
        radio_(ArduinoBleLinkConfig()),crypto_(),slot_(),phase_(Phase::None),lifecycle_(*this),
        physicalOpened_(0),purpose_(UnoWifiPurpose::EmptyNetwork),normalStarted_(false),
        setup_(false),used_(false),polling_(false),recovery_(false),committed_(false),enrolled_(false),pinReady_(false),button_(){}
    ~RenesasUnoWifiAdminExtension(){stopAll();}
    Result attach(Client& client){return Base::attach(client);}
    Result attachTime(ITimeSync& time){return Base::attachTime(time);}
    IFrameTransport& carrier(Stack& stack){return Base::carrier(stack);}
    IProductLifecycle& lifecycle(IProductLifecycle&){return lifecycle_;}
    uint16_t capabilities()const{return Base::capabilities();}

    // Product physical-input owner calls once, outside poll/callbacks. Timestamp
    // is captured at the original button/setup action, never supplied over BLE.
    Result beginSetupWindow(UnoWifiPurpose purpose,uint32_t originalPhysicalOpenedAt){
        if(!setupConfigured())return Result::failure(ErrorCode::NotConfigured);
        if((used_ && originalPhysicalOpenedAt==physicalOpened_) || polling_ || !normalStarted_ || recovery_ ||
            stack_.clock().monotonicMillis()-originalPhysicalOpenedAt>=60000U)
            return Result::failure(ErrorCode::StateConflict);
        if(purpose!=UnoWifiPurpose::EmptyNetwork && purpose!=UnoWifiPurpose::ReplaceNetwork)
            return Result::failure(ErrorCode::InvalidArgument);
        // Only this window's enrollment can authorize its phase transition.
        // Keep both observations latched until the next accepted window.
        committed_=false;enrolled_=false;
        used_=true;physicalOpened_=originalPhysicalOpenedAt;purpose_=purpose;
        normal_.stop();normalStarted_=false;
        if(normal_.hasPendingStop()){recovery_=true;return Result::failure(ErrorCode::WouldBlock);}
        setup_=true;
        uint32_t epoch=0;Result r=access_.loadAccessEpoch(epoch);
        if(r){
            phase_=Phase::Wifi;new (&slot_) UnoWifiProvisioningReceiver(radio_,stack_.clock(),stack_.random(),
                crypto_,stack_.deviceInstance(),access_,stack_.platform().wifiCredentials(),*this);
            r=wifi().start(purpose,physicalOpened_);
        }else if(r.code()==ErrorCode::NotFound){
            phase_=Phase::Enrollment;new (&slot_) RenesasUnoSignedEnrollmentStage(radio_,stack_.clock(),stack_.random(),
                crypto_,stack_.deviceInstance(),access_);
            r=enrollment().start(physicalOpened_);
        }
        if(!r)finishSetup(true);
        return r;
    }
    bool requiresRecovery()const{return recovery_;}
    bool wifiCommitObserved()const{return committed_;}
    bool enrollmentObserved()const{return enrolled_;}
private:
    static bool setupConfigured(){
#if defined(BLINKER_UNO_WIFI_SETUP_BUTTON_PIN)
        return true;
#else
        return false; // Unwired/default board never opens or advertises setup.
#endif
    }
    bool hciClosed()const{return HCIVirtualTransportAT.shutdownComplete() && !HCIVirtualTransportAT.failed() &&
        !modem.hciQuarantined() && !renesasUnoModemOwner().quarantined();}
    uint32_t physicalOpenedAt() const override { return physicalOpened_; }
    Result validate(UnoWifiPurpose purpose)override{
        if(!setup_ || pollingNormal_() || purpose!=purpose_ ||
            stack_.clock().monotonicMillis()-physicalOpened_>=60000U ||
            renesasUnoModemOwner().quarantined() || modem.hciQuarantined())
            return Result::failure(ErrorCode::StateConflict);
        if(purpose==UnoWifiPurpose::EmptyNetwork)
            return stack_.platform().wifiCredentials().verifyInitialNetworkEmpty();
        WifiCredentialProfile profile;
        const Result r=stack_.platform().wifiCredentials().load(profile);
        clearWifiCredentialProfile(profile);return r;
    }
    bool pollingNormal_()const{return normalStarted_ || normal_.hasPendingStop();}
    Result startNormal(){
        if(recovery_ || setup_)return Result::failure(ErrorCode::StateConflict);
        const Result r=normal_.start();normalStarted_=r.ok();return r;
    }
    void finishSetup(bool resume){
        if(!setup_)return;
        if(phase_==Phase::Wifi){
            committed_=committed_ || wifi().committed();
            recovery_=recovery_ || wifi().requiresRecovery();wifi().stop();
            wifi().~UnoWifiProvisioningReceiver();
        }else if(phase_==Phase::Enrollment){
            enrolled_=enrolled_ || enrollment().enrolled();enrollment().stop();
            recovery_=recovery_ || enrollment().requiresRecovery();
            enrollment().~RenesasUnoSignedEnrollmentStage();
        }
        phase_=Phase::None;
        recovery_=recovery_ || !hciClosed();
        setup_=false;
        if(resume && !recovery_){const Result r=startNormal();if(!r)recovery_=true;}
    }
    void poll(uint32_t budget){
        if(polling_)return;
#if defined(BLINKER_UNO_WIFI_SETUP_BUTTON_PIN)
        if(normalStarted_ && !setup_ && !recovery_){
            if(!pinReady_){pinMode(BLINKER_UNO_WIFI_SETUP_BUTTON_PIN,INPUT_PULLUP);pinReady_=true;}
            uint32_t physicalOpened=0;
            if(button_.sample(digitalRead(BLINKER_UNO_WIFI_SETUP_BUTTON_PIN)==LOW,
                stack_.clock().monotonicMillis(),physicalOpened)){
                const UnoWifiPurpose purpose=stack_.platform().wifiCredentials().hasActiveProfile()?
                    UnoWifiPurpose::ReplaceNetwork:UnoWifiPurpose::EmptyNetwork;
                (void)beginSetupWindow(purpose,physicalOpened);
            }
        }
#endif
        polling_=true;
        if(setup_){
            bool running=false;
            if(phase_==Phase::Wifi){wifi().poll(budget);committed_=committed_ || wifi().committed();
                recovery_=recovery_ || wifi().requiresRecovery();running=wifi().running();}
            else if(phase_==Phase::Enrollment){enrollment().poll(budget);running=enrollment().running();
                enrolled_=enrolled_ || enrollment().enrolled();recovery_=recovery_ || enrollment().requiresRecovery();}
            if(HCIVirtualTransportAT.failed() || modem.hciQuarantined()){
                recovery_=true;finishSetup(false);
            }else if(!running){
                if(phase_==Phase::Enrollment && enrolled_ && stack_.clock().monotonicMillis()-physicalOpened_<60000U){
                    enrollment().stop();
                    const bool verified=hciClosed() && !enrollment().requiresRecovery() && enrollment().verifyInstalledRoot().ok();
                    enrollment().~RenesasUnoSignedEnrollmentStage();phase_=Phase::None;
                    if(!verified || recovery_){recovery_=true;setup_=false;}
                    else{phase_=Phase::Wifi;new (&slot_) UnoWifiProvisioningReceiver(radio_,stack_.clock(),stack_.random(),
                        crypto_,stack_.deviceInstance(),access_,stack_.platform().wifiCredentials(),*this);
                        const Result r=wifi().start(purpose_,physicalOpened_);if(!r)finishSetup(true);}
                }else finishSetup(true);
            }
        }else if(!recovery_)normal_.poll(budget);
        polling_=false;
    }
    void stopAll(){
        normal_.stop();normalStarted_=false;
        if(setup_)finishSetup(false);
    }
    Stack& stack_;IProductLifecycle& normal_;DeviceAccessStore access_;
    RenesasUnoModemBleLink<ArduinoBleLink> radio_;ArduinoCryptoProvider crypto_;
    enum class Phase:uint8_t{None,Enrollment,Wifi};
    typename std::aligned_union<0,UnoWifiProvisioningReceiver,RenesasUnoSignedEnrollmentStage>::type slot_;
    Phase phase_;
    UnoWifiProvisioningReceiver& wifi(){return *reinterpret_cast<UnoWifiProvisioningReceiver*>(&slot_);}
    RenesasUnoSignedEnrollmentStage& enrollment(){return *reinterpret_cast<RenesasUnoSignedEnrollmentStage*>(&slot_);}
    Lifecycle lifecycle_;
    uint32_t physicalOpened_;UnoWifiPurpose purpose_;
    bool normalStarted_,setup_,used_,polling_,recovery_,committed_,enrolled_,pinReady_;
    UnoPhysicalSetupButton button_;
};
}}} // namespace blinker::integration::official_detail
#endif
