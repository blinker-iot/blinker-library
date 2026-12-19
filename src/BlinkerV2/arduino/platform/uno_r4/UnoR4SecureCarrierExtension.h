#ifndef BLINKER_UNO_R4_SECURE_CARRIER_EXTENSION_H
#define BLINKER_UNO_R4_SECURE_CARRIER_EXTENSION_H
#include "../../ports/uno_r4/UnoR4SecureCarrierPort.h"
#include "../../ports/arduino/PortableEd25519.h"
#include "../../config/PortableServerKeys.h"
#include <BlinkerV2/provisioning/BleEnrollmentCompletionLatch.h>
#include <BlinkerV2/provisioning/UnoWifiProvisioningApplication.h>
#include <BlinkerV2/runtime/UnoPhysicalSetupButton.h>
#include <BlinkerV2/security/Ed25519ServerKeyRingVerifier.h>
#include <type_traits>
#include <new>
#if defined(BLINKER_UNO_WIFI_SETUP_BUTTON_PIN) && (BLINKER_UNO_WIFI_SETUP_BUTTON_PIN < 0 || BLINKER_UNO_WIFI_SETUP_BUTTON_PIN >= 20)
#error "UNO setup button requires an explicitly assigned free digital input"
#endif
namespace blinker { namespace integration { namespace official_detail {
// Scheme B: RA4 owns authorization/storage/tasks. Bridge owns only the secure bearer.
template<typename Stack,typename Base>
class RenesasUnoSecureCarrierExtension:public Base,private IUnoWifiSetupAdmission,private IUnoSecureCarrierAdmission {
 enum class Phase:uint8_t{None,Enrollment,Wifi};
 class GuardedAccessBlob:public IAtomicBlobStore{
 public:GuardedAccessBlob(RenesasUnoSecureCarrierExtension& o,IAtomicBlobStore& b):owner(o),blob(b){}
  Result load(MutableByteSpan out,size_t& n)override{return blob.load(out,n);}
  Result replace(ByteView v)override{
   if(!owner.enrollmentWriteAllowed())return Result::failure(ErrorCode::StateConflict);
   Result r=blob.replace(v);
   if(!r || !owner.enrollmentWriteAllowed()){owner.recovery_=true;return !r?r:Result::failure(ErrorCode::StateConflict);}return r;
  }
  Result clear()override{return Result::failure(ErrorCode::UnsupportedFeature);}
  StorageProtection protection()const override{return blob.protection();}
 private:RenesasUnoSecureCarrierExtension& owner;IAtomicBlobStore& blob;
 };
 struct EnrollmentStage{
  ArduinoEd25519DigestVerifier crypto;Ed25519ServerKeyRingVerifier signature;BleEnrollmentGrantVerifier grant;
  BleEnrollmentApplication app;BleEnrollmentCompletionLatch completion;UnoSecureCarrierParticipant participant;
  EnrollmentStage(const DeviceInstanceId& id,IRandom& random,IClock& clock,IDeviceAccessStore& access,
      IUnoSecureCarrierTransport& port,IUnoSecureCarrierAdmission& admission):crypto(),
      signature(crypto,official::serverSigningKeys,official::serverSigningKeysCount),grant(signature),
      app(id,random,clock,grant,access,config()),completion(app,access,&sent,this),participant(completion,port,clock,admission){}
  static BleEnrollmentApplicationConfig config(){BleEnrollmentApplicationConfig c;
   c.serverKeyId=official::serverSigningKeysCount?official::serverSigningKeys[0].keyId:0;
   c.signatureAlgorithm=ServerSignatureAlgorithm::Ed25519;return c;}
  static uint32_t sent(void* p){return static_cast<EnrollmentStage*>(p)->participant.lastSentMessage();}
 };
 struct WifiStage{
  UnoWifiProvisioningApplication app;UnoSecureCarrierParticipant participant;
  WifiStage(const DeviceInstanceId& id,IRandom& random,IClock& clock,IDeviceAccessStore& access,WifiCredentialStore& sink,
      IUnoWifiSetupAdmission& wifiAdmission,IUnoSecureCarrierTransport& port,IUnoSecureCarrierAdmission& admission)
    :app(id,random,clock,access,sink,wifiAdmission),participant(app,port,clock,admission){}
 };
 class Lifecycle:public IProductLifecycle{
 public:explicit Lifecycle(RenesasUnoSecureCarrierExtension& o):owner(o){}
  Result attach(Client& c)override{return owner.normal_.attach(c);}
  Result attachTime(Client& c,ITimeSync& t)override{return owner.normal_.attachTime(c,t);}
  Result start()override{return owner.startNormal();}void stop()override{owner.stopAll();}
  void poll(uint32_t budget)override{owner.poll(budget);}
  bool hasPendingStop()const override{return owner.normal_.hasPendingStop();}
  ProductLifecycleStatus status()const override{
   if(owner.recovery_)return ProductLifecycleStatus(ProductLifecycleState::Fault,ErrorCode::StateConflict);
   if(owner.setup_)return ProductLifecycleStatus(ProductLifecycleState::Provisioning);return owner.normal_.status();}
  ProductCapabilities capabilities()const override{return ProductCapabilities(owner.normal_.capabilities().flags|
   (owner.configured()?ProductCapabilityBleSetup:0U));}
 private:RenesasUnoSecureCarrierExtension& owner;
 };
public:
 RenesasUnoSecureCarrierExtension(Stack& stack,IProductLifecycle& wifi):Base(stack,wifi),stack_(stack),
  normal_(Base::lifecycle(wifi)),blob_(*this,stack.platform().storage().deviceAccessBlob()),access_(blob_),port_(),slot_(),
  lifecycle_(*this),phase_(Phase::None),opened_(0),generation_(0),owner_(),purpose_(UnoWifiPurpose::EmptyNetwork),
  normalStarted_(false),setup_(false),polling_(false),recovery_(false),committed_(false),enrolled_(false),pinReady_(false),button_(){}
 ~RenesasUnoSecureCarrierExtension(){stopAll();}
 Result attach(Client& c){return Base::attach(c);}Result attachTime(ITimeSync& t){return Base::attachTime(t);}
 IFrameTransport& carrier(Stack& s){return Base::carrier(s);}IProductLifecycle& lifecycle(IProductLifecycle&){return lifecycle_;}
 uint16_t capabilities()const{return Base::capabilities();}
 Result beginSetupWindow(UnoWifiPurpose purpose,uint32_t original){
  if(!configured())return Result::failure(ErrorCode::NotConfigured);
  if(setup_ || polling_ || recovery_ || !normalStarted_ || generation_==UINT32_MAX ||
      stack_.clock().monotonicMillis()-original>=60000U ||
      (purpose!=UnoWifiPurpose::EmptyNetwork && purpose!=UnoWifiPurpose::ReplaceNetwork))return Result::failure(ErrorCode::StateConflict);
  // Keep the last observation through close and rejected attempts. A new
  // physical window starts without a WiFi commit or enrollment of its own.
  committed_=false;enrolled_=false;
  opened_=original;purpose_=purpose;normal_.stop();normalStarted_=false;
  if(normal_.hasPendingStop()){recovery_=true;return Result::failure(ErrorCode::WouldBlock);}
  setup_=true;Result r=stack_.random().fill(MutableByteSpan(owner_,16));
  if(r && !uno_carrier::nonzero(ByteView(owner_,16),16))r=Result::failure(ErrorCode::InternalError);
  uint32_t epoch=0;if(r){r=access_.loadAccessEpoch(epoch);
   if(r)r=startPhase(Phase::Wifi);
   else if(r.code()==ErrorCode::NotFound)r=startPhase(Phase::Enrollment);}
  if(!r)finish(true);return r;
 }
 bool requiresRecovery()const{return recovery_;}bool wifiCommitObserved()const{return committed_;}
 bool enrollmentObserved()const{return enrolled_;}
private:
 static bool configured(){
#if defined(BLINKER_UNO_WIFI_SETUP_BUTTON_PIN)
  return true;
#else
  return false;
#endif
 }
 bool live()const{return setup_ && !normalStarted_ && !normal_.hasPendingStop() && !recovery_ &&
  stack_.clock().monotonicMillis()-opened_<60000U && !modem.secureCarrierFaulted() && !renesasUnoModemOwner().quarantined();}
 bool enrollmentWriteAllowed()const{return phase_==Phase::Enrollment && live();}
 uint32_t physicalOpenedAt() const override { return opened_; }
 Result validate(uno_carrier::Mode mode,uint32_t original)override{
  if(!live() || original!=opened_ || (mode==uno_carrier::Mode::FirstEnrollment)!=(phase_==Phase::Enrollment))
   return Result::failure(ErrorCode::StateConflict);
  return Result::success();
 }
 Result validate(UnoWifiPurpose purpose)override{
  if(!live() || phase_!=Phase::Wifi || purpose!=purpose_)return Result::failure(ErrorCode::StateConflict);
  if(purpose==UnoWifiPurpose::EmptyNetwork)return stack_.platform().wifiCredentials().verifyInitialNetworkEmpty();
  WifiCredentialProfile p;Result r=stack_.platform().wifiCredentials().load(p);clearWifiCredentialProfile(p);return r;
 }
 Result startPhase(Phase next){
  if(!live() || generation_==UINT32_MAX)return Result::failure(ErrorCode::StateConflict);
  ++generation_;phase_=next;
  if(next==Phase::Enrollment)new(&slot_)EnrollmentStage(stack_.deviceInstance(),stack_.random(),stack_.clock(),access_,port_,*this);
  else new(&slot_)WifiStage(stack_.deviceInstance(),stack_.random(),stack_.clock(),access_,stack_.platform().wifiCredentials(),*this,port_,*this);
  uint8_t locator[8]={};Result r=stack_.random().fill(MutableByteSpan(locator,8));
  if(r)r=participant().start(next==Phase::Enrollment?uno_carrier::Mode::FirstEnrollment:uno_carrier::Mode::AdminWifi,
   ByteView(stack_.deviceInstance().bytes,16),ByteView(owner_,16),generation_,ByteView(locator,8),opened_);
  secureZero(MutableByteSpan(locator,8));return r;
 }
 UnoSecureCarrierParticipant& participant(){return phase_==Phase::Enrollment?enrollment().participant:wifi().participant;}
 EnrollmentStage& enrollment(){return *reinterpret_cast<EnrollmentStage*>(&slot_);}
 WifiStage& wifi(){return *reinterpret_cast<WifiStage*>(&slot_);}
 void retire(){
  if(phase_==Phase::None)return;
  if(phase_==Phase::Wifi){committed_=committed_||wifi().app.committed();recovery_=recovery_||wifi().app.requiresRecovery();}
  participant().stop();recovery_=recovery_||participant().requiresRecovery()||!participant().shutdownComplete();
  if(phase_==Phase::Enrollment){enrollment().completion.observe(enrollment().participant.responsePending(),true);
   recovery_=recovery_||enrollment().completion.requiresRecovery();enrollment().~EnrollmentStage();}
  else wifi().~WifiStage();phase_=Phase::None;
 }
 void finish(bool resume){retire();setup_=false;secureZero(MutableByteSpan(owner_,16));
  if(resume && !recovery_){Result r=startNormal();if(!r)recovery_=true;}}
 Result startNormal(){if(recovery_||setup_)return Result::failure(ErrorCode::StateConflict);
  Result r=normal_.start();normalStarted_=r.ok();return r;}
 void poll(uint32_t budget){
  if(polling_)return;
#if defined(BLINKER_UNO_WIFI_SETUP_BUTTON_PIN)
  if(normalStarted_&&!setup_&&!recovery_){if(!pinReady_){pinMode(BLINKER_UNO_WIFI_SETUP_BUTTON_PIN,INPUT_PULLUP);pinReady_=true;}
   uint32_t original=0;if(button_.sample(digitalRead(BLINKER_UNO_WIFI_SETUP_BUTTON_PIN)==LOW,stack_.clock().monotonicMillis(),original))
    (void)beginSetupWindow(stack_.platform().wifiCredentials().hasActiveProfile()?UnoWifiPurpose::ReplaceNetwork:UnoWifiPurpose::EmptyNetwork,original);}
#endif
  polling_=true;
  if(setup_ && phase_!=Phase::None){
   participant().poll();
   if(phase_==Phase::Wifi){if(participant().canPollApplication())wifi().app.poll();
    committed_=committed_||wifi().app.committed();recovery_=recovery_||wifi().app.requiresRecovery();}
   else{
    enrollment().completion.observe(participant().responsePending(),!participant().running());
    if(enrollment().completion.settled()){
     enrolled_=true;participant().stop();
     const bool verified=participant().shutdownComplete()&&!participant().requiresRecovery()&&
      !enrollment().completion.requiresRecovery()&&enrollment().completion.verifyInstalledRoot().ok()&&live();
     retire();if(verified&&!recovery_){const Result r=startPhase(Phase::Wifi);if(!r)finish(true);}
     else{recovery_=true;finish(false);}
    }
   }
   if(setup_ && phase_!=Phase::None && (!participant().running()||recovery_))finish(true);
  }else if(!recovery_)normal_.poll(budget);
  polling_=false;
 }
 void stopAll(){normal_.stop();normalStarted_=false;if(setup_)finish(false);}
 Stack& stack_;IProductLifecycle& normal_;GuardedAccessBlob blob_;DeviceAccessStore access_;UnoR4SecureCarrierPort port_;
 typename std::aligned_union<0,EnrollmentStage,WifiStage>::type slot_;Lifecycle lifecycle_;Phase phase_;
 uint32_t opened_,generation_;uint8_t owner_[16];UnoWifiPurpose purpose_;
 bool normalStarted_,setup_,polling_,recovery_,committed_,enrolled_,pinReady_;UnoPhysicalSetupButton button_;
};
}}}
#endif
