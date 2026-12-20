#pragma once
#include <Arduino.h>
#include <network_provisioning/manager.h>
#include <BlinkerV2/interface/IBleModeLink.h>
#include <BlinkerV2/interface/IWifiStation.h>
#include <BlinkerV2/interface/IP256DigestVerifier.h>
#include <BlinkerV2/identity/DeviceAccessStore.h>
#include <BlinkerV2/provisioning/WifiCredentialStore.h>
#include <BlinkerV2/arduino/ports/arduino/HardwareRandom.h>
#include "DeterministicNoiseCrypto.h"
#include <map>
#include <string>
#include <vector>
#include <cstring>
#include <BlinkerV2/protocol/ble/Fragment.h>
// Only native platform implementations are substituted. Product, Stack,
// DirectBleExtension, Client, stores, manager adapter and lifecycle stay real.
#define BLINKER_V2_ARDUINO_ESP32_WIFI_PLATFORM_H
#define BLINKER_V2_ARDUINO_PORTS_ESP32_CRYPTO_H
#define BLINKER_V2_ARDUINO_PORTS_ESP32_NIMBLE_H
#define BLINKER_V2_ARDUINO_PORTS_ESP32_STORAGE_H
namespace native_fixture {
inline std::map<std::string,std::vector<uint8_t>> blobs;
inline int writes=0,clears=0;inline uint8_t rng=1;
inline std::function<void(const std::string&)> onLoad;
inline std::function<void(const std::string&)> onReplace;
inline std::function<void()> onDirectStop;
inline int directStarts=0,directStops=0;
inline bool holdDirectStop=false,failDirectStop=false;
inline std::string failReplaceKey;inline int failedReplaces=0;
inline blinker::ErrorCode failReplaceError=blinker::ErrorCode::InternalError;
inline std::vector<std::vector<uint8_t>> packets;
inline bool blockSend=false;
inline size_t failPacketAbove=0;
inline bool holdDisconnect=false;
inline unsigned sendAttempts=0,disconnectRequests=0;
inline std::function<void()> onLinkPoll,onSendPacket,onCloudConnect;
inline bool wifiUnavailable=false;
inline unsigned wifiJoinFailures=0;
inline uint8_t expectedGrantDigest[32]={};
inline unsigned signatureCalls=0;
inline bool rejectSignature=false;
inline std::function<void()> onVerify;
}
namespace blinker {
inline Result PlatformHardwareRandom::fill(MutableByteSpan out){for(size_t i=0;i<out.size;++i)out.data[i]=++native_fixture::rng;return Result::success();}
struct Esp32NvsBlobStoreConfig{const char*namespaceName=nullptr;const char*key=nullptr;size_t maximumSize=0;};
inline Esp32NvsBlobStoreConfig esp32BlobStorageConfig(const char*n,const char*k,size_t s){return {n,k,s};}
class Esp32NvsAtomicBlobStore:public IAtomicBlobStore{
 std::string key_;
public:explicit Esp32NvsAtomicBlobStore(Esp32NvsBlobStoreConfig c):key_(c.namespaceName?c.namespaceName:"unnamed"){}
 Result begin(){return Result::success();}void end(){}
 Result load(MutableByteSpan out,size_t&w)override{if(native_fixture::onLoad)native_fixture::onLoad(key_);auto i=native_fixture::blobs.find(key_);w=0;if(i==native_fixture::blobs.end())return Result::failure(ErrorCode::NotFound);if(out.size<i->second.size())return Result::failure(ErrorCode::CapacityExceeded);w=i->second.size();memcpy(out.data,i->second.data(),w);return Result::success();}
 Result replace(ByteView x)override{if(native_fixture::onReplace)native_fixture::onReplace(key_);if(key_==native_fixture::failReplaceKey){++native_fixture::failedReplaces;return Result::failure(native_fixture::failReplaceError);}native_fixture::blobs[key_]=std::vector<uint8_t>(x.data,x.data+x.size);++native_fixture::writes;return Result::success();}
 Result clear()override{native_fixture::blobs.erase(key_);++native_fixture::clears;return Result::success();}
 StorageProtection protection()const override{return StorageProtection::HardwareBackedSealed;}
};
class Esp32MbedTlsCryptoProvider:public DeterministicTestCrypto,public IP256DigestVerifier{
public:Result verifyDigest(ByteView key,ByteView digest,ByteView signature)override{
 ++native_fixture::signatureCalls;
#ifdef BLINKER_TEST_VERIFY_TASK_GRANT
 return verifyLoopbackGrant(key,digest,signature);
#else
 const bool match=key.size==65&&digest.size==32&&signature.size==64&&
  constantTimeEqual(digest,ByteView(native_fixture::expectedGrantDigest,32));
 if(native_fixture::onVerify)native_fixture::onVerify();
 return match&&!native_fixture::rejectSignature?Result::success():Result::failure(ErrorCode::AuthenticationRequired);
#endif
}
};
class Esp32NimBleLink:public IBleModeLink{
 ble::ModeProfile profile_;BleLinkState state_=BleLinkState::Stopped;
public:
 inline static Esp32NimBleLink* instance=nullptr;
 BleSessionInfo session;
 BlePacketReceiver receiver=nullptr;void* receiverContext=nullptr;
 BleSessionHandler connected=nullptr,disconnected=nullptr;void* sessionContext=nullptr;
 Esp32NimBleLink(){instance=this;}
 ~Esp32NimBleLink(){if(instance==this)instance=nullptr;}
 Result configureBleProfile(const ble::ModeProfile&p)override{if(state_!=BleLinkState::Stopped)return Result::failure(ErrorCode::WouldBlock);profile_=p;return Result::success();}
 Result refreshBleProfile(const ble::ModeProfile&p)override{profile_=p;return Result::success();}
 ble::ModeProfile bleProfile()const override{return profile_;}
 Result start()override{if(native_fixture::manager){++native_fixture::overlaps;return Result::failure(ErrorCode::StateConflict);}native_fixture::direct=true;++native_fixture::directStarts;state_=BleLinkState::Ready;return Result::success();}
 // Actual native contract: void stop discards tryStop's failure; failed native
 // retirement retains the owner and cannot imply shutdownComplete.
 void stop()override{(void)tryStop();}
 Result tryStop(){
  if(native_fixture::direct){++native_fixture::directStops;if(native_fixture::onDirectStop)native_fixture::onDirectStop();
   if(native_fixture::holdDirectStop||native_fixture::failDirectStop){state_=BleLinkState::Error;return Result::failure(native_fixture::failDirectStop?ErrorCode::InternalError:ErrorCode::WouldBlock);}}
  if(session.connected){const Result closed=disconnectSession(session.sessionId);if(!closed)return closed;}
  native_fixture::direct=false;state_=BleLinkState::Stopped;return Result::success();
 }
 bool shutdownComplete()const{return !native_fixture::direct&&state_==BleLinkState::Stopped;}
 void poll(uint32_t)override{if(native_fixture::onLinkPoll)native_fixture::onLinkPoll();}BleLinkState state()const override{return state_;}
 ErrorCode lastError()const override{return ErrorCode::Ok;}size_t sessionCount()const override{return session.connected?1:0;}
 Result sessionAt(size_t i,BleSessionInfo& out)const override{if(i||!session.connected)return Result::failure(ErrorCode::NotFound);out=session;return Result::success();}
 Result sendPacket(uint32_t id,ByteView b)override{
  ++native_fixture::sendAttempts;
  if(!session.connected||id!=session.sessionId)return Result::failure(ErrorCode::NotConnected);
  if(native_fixture::onSendPacket)native_fixture::onSendPacket();
  if(native_fixture::failPacketAbove&&b.size>native_fixture::failPacketAbove)return Result::failure(ErrorCode::CapacityExceeded);
  if(native_fixture::blockSend)return Result::failure(ErrorCode::WouldBlock);
  native_fixture::packets.emplace_back(b.data,b.data+b.size);return Result::success();}
 void setPacketReceiver(BlePacketReceiver r,void*c)override{receiver=r;receiverContext=c;}
 void setSessionHandlers(BleSessionHandler c,BleSessionHandler d,void*x)override{connected=c;disconnected=d;sessionContext=x;}
 void connect(uint32_t id){session=BleSessionInfo();session.sessionId=id;session.maxPacketSize=244;session.connected=session.notifyEnabled=true;if(connected)connected(sessionContext,session);}
 Result disconnectSession(uint32_t id)override{++native_fixture::disconnectRequests;if(!session.connected||id!=session.sessionId)return Result::failure(ErrorCode::NotFound);if(native_fixture::holdDisconnect)return Result::failure(ErrorCode::WouldBlock);session.connected=false;if(disconnected)disconnected(sessionContext,session);return Result::success();}
 size_t inboundPacketSize=20, injectedPackets=0;
 std::function<bool()> continueAfterFirstFragment;
 void inject(ByteView record,uint8_t id){
  if(!receiver)throw std::runtime_error("NO_REAL_PACKET_RECEIVER");
  if(inboundPacketSize<20||inboundPacketSize>session.maxPacketSize||inboundPacketSize>244)throw std::runtime_error("PACKET_LIMIT");
  size_t offset=0;uint8_t index=0;
  while(offset<record.size){uint8_t bytes[244];const size_t n=std::min(record.size-offset,inboundPacketSize-ble::kFragmentHeaderSize);ble::FragmentHeader h;
   h.flags=offset==0?ble::FragmentFlagStart:ble::FragmentFlagNone;if(offset+n==record.size)h.flags|=ble::FragmentFlagEnd;
   h.frameId=id;h.index=index++;if(!ble::encodeFragmentHeader(h,MutableByteSpan(bytes,sizeof(bytes))))throw std::runtime_error("FRAGMENT");
   ++injectedPackets;
   memcpy(bytes+ble::kFragmentHeaderSize,record.data+offset,n);receiver(receiverContext,session,ByteView(bytes,n+ble::kFragmentHeaderSize));offset+=n;
   if(index==1 && offset<record.size && continueAfterFirstFragment && !continueAfterFirstFragment())return;}
 }
};
namespace integration{namespace official_detail{
class FixtureNetworkClient{
public:void setCACert(const char*){}template<class T>int connect(T,uint16_t,int32_t=0){
 if(native_fixture::onCloudConnect)native_fixture::onCloudConnect();
 return 0;
}
 size_t write(const uint8_t*,size_t n){return n;}int available(){return 0;}int read(){return -1;}bool connected(){return false;}void stop(){}
};
class FixtureStation:public IWifiStation{
 WifiStationState s_=WifiStationState::Stopped;
public:
 Result start(const WifiNetworkConfig&)override{
  s_=native_fixture::wifiUnavailable?WifiStationState::Connecting:WifiStationState::Connected;
  return Result::success();
 }
 void poll()override{
  if(s_==WifiStationState::Connecting){
   s_=WifiStationState::Failed;
   ++native_fixture::wifiJoinFailures;
  }
 }
 void stop()override{s_=WifiStationState::Stopped;}
 WifiStationState state()const override{return s_;}
 ErrorCode lastError()const override{return s_==WifiStationState::Failed?ErrorCode::NotConnected:ErrorCode::Ok;}
};
class Esp32WifiNetworkPlatform{
 Esp32NvsAtomicBlobStore instance_{{"instance"}},selector_{{"selector"}},slot0_{{"wifi0"}},slot1_{{"wifi1"}};
 WifiCredentialStore wifi_{selector_,slot0_,slot1_};FixtureStation station_;FixtureNetworkClient net_,mqtt_;
public:using CloudSessionClient=FixtureNetworkClient;using MqttClient=FixtureNetworkClient;
 Result begin(){return wifi_.begin();}void end(){wifi_.end();}void configureSecurity(){}
 IAtomicBlobStore&deviceInstanceBlob(){return instance_;}WifiCredentialStore&wifiCredentials(){return wifi_;}
 IWifiStation&wifiStation(){return station_;}FixtureNetworkClient&controlNetwork(){return net_;}FixtureNetworkClient&mqttNetwork(){return mqtt_;}
};
}}}
