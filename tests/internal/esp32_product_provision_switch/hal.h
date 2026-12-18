#pragma once
#include <Arduino.h>
#include <network_provisioning/manager.h>
#include <BlinkerV2/interface/IBleModeLink.h>
#include <BlinkerV2/interface/IWifiStation.h>
#if defined(BLINKER_TEST_NATIVE_ESP32_STATION)
#include <BlinkerV2/arduino/ports/esp32/Esp32WiFi.h>
inline WiFiClass WiFi;
#endif
#include <BlinkerV2/interface/IP256DigestVerifier.h>
#include <BlinkerV2/identity/DeviceAccessStore.h>
#include <BlinkerV2/provisioning/WifiCredentialStore.h>
#include <BlinkerV2/arduino/ports/arduino/HardwareRandom.h>
#include "DeterministicNoiseCrypto.h"
#include <map>
#include <string>
#include <vector>
#include <cstring>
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
public:Result verifyDigest(ByteView,ByteView,ByteView)override{return Result::failure(ErrorCode::AuthenticationRequired);}
};
class Esp32NimBleLink:public IBleModeLink{
 ble::ModeProfile profile_;BleLinkState state_=BleLinkState::Stopped;
public:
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
  native_fixture::direct=false;state_=BleLinkState::Stopped;return Result::success();
 }
 bool shutdownComplete()const{return !native_fixture::direct&&state_==BleLinkState::Stopped;}
 void poll(uint32_t)override{}BleLinkState state()const override{return state_;}
 ErrorCode lastError()const override{return ErrorCode::Ok;}size_t sessionCount()const override{return 0;}
 Result sessionAt(size_t,BleSessionInfo&)const override{return Result::failure(ErrorCode::NotFound);}
 Result sendPacket(uint32_t,ByteView)override{return Result::success();}
 void setPacketReceiver(BlePacketReceiver,void*)override{}
 void setSessionHandlers(BleSessionHandler,BleSessionHandler,void*)override{}
};
namespace integration{namespace official_detail{
class FixtureNetworkClient{
public:void setCACert(const char*){}template<class T>int connect(T,uint16_t,int32_t=0){return 0;}
 size_t write(const uint8_t*,size_t n){return n;}int available(){return 0;}int read(){return -1;}bool connected(){return false;}void stop(){}
};
#if defined(BLINKER_TEST_NATIVE_ESP32_STATION)
using FixtureStation = Esp32WifiStation;
#else
class FixtureStation:public IWifiStation{
 WifiStationState s_=WifiStationState::Stopped;
public:Result start(const WifiNetworkConfig&)override{s_=WifiStationState::Connected;return Result::success();}
 void poll()override{}void stop()override{s_=WifiStationState::Stopped;}
 WifiStationState state()const override{return s_;}ErrorCode lastError()const override{return ErrorCode::Ok;}
};
#endif
class Esp32WifiNetworkPlatform{
 Esp32NvsAtomicBlobStore instance_{{"instance"}},selector_{{"selector"}},slot0_{{"wifi0"}},slot1_{{"wifi1"}};
 WifiCredentialStore wifi_{selector_,slot0_,slot1_};FixtureStation station_;FixtureNetworkClient net_,mqtt_;
public:using CloudSessionClient=FixtureNetworkClient;using MqttClient=FixtureNetworkClient;
 Result begin(){return wifi_.begin();}void end(){wifi_.end();}void configureSecurity(){}
 IAtomicBlobStore&deviceInstanceBlob(){return instance_;}WifiCredentialStore&wifiCredentials(){return wifi_;}
 IWifiStation&wifiStation(){return station_;}FixtureNetworkClient&controlNetwork(){return net_;}FixtureNetworkClient&mqttNetwork(){return mqtt_;}
};
}}}
