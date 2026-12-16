#ifndef BLINKER_ESP8266_ATOMIC_STORAGE_H
#define BLINKER_ESP8266_ATOMIC_STORAGE_H
#include "Esp8266AtomicFlash.h"
#include "../../../core/SecureMemory.h"
#include "Esp8266AtomicBlobBank.h"
namespace blinker {
// Explicit alternative to Esp8266EepromBlobBank. Construct before the product;
// use this SAME owner for all four blob views. No fallback to legacy EEPROM.
// Migration/admission are maintenance operations BEFORE any legacy EEPROM user
// starts, under exclusive product ownership. Normal begin never calls either.
class Esp8266AtomicStorage {
 Esp8266AtomicFlash flash_;Esp8266AtomicBank raw_;Esp8266AtomicBlobBank views_;
public:
 explicit Esp8266AtomicStorage(Esp8266AtomicBankLayout l):flash_(l),raw_(flash_,l),views_(raw_){}
 Esp8266AtomicStorage(const Esp8266AtomicStorage&)=delete;
 Esp8266AtomicStorage& operator=(const Esp8266AtomicStorage&)=delete;
 Result begin(){return views_.begin();}
 Result requireFreshAdmission(){return raw_.requireFreshAdmission();}
 Result installVerifiedFirstNetwork(IRandom& random,const WifiNetworkConfig& network){
  return views_.installVerifiedFirstNetwork(random,network);
 }
 void end(){} // No implicit EEPROM commit or format.
 Result admitErasedBankExplicitly(){return raw_.initializeErasedReferenceMedia();}
 Result migrateLegacyReadOnly(){
  alignas(4) uint8_t original[1024],second[1024];
  Result r=flash_.readLegacy(MutableByteSpan(original,1024));
  if(r)r=flash_.readLegacy(MutableByteSpan(second,1024));
  if(r&&memcmp(original,second,1024))r=Result::failure(ErrorCode::StateConflict);
  if(r)r=views_.migrateLegacySnapshot(ByteView(original,1024));
  secureZero(MutableByteSpan(original,1024));secureZero(MutableByteSpan(second,1024));return r;
 }
 IAtomicBlobStore& deviceInstanceBlob(){return views_.deviceInstanceBlob();}
 IAtomicBlobStore& wifiSelectorBlob(){return views_.wifiSelectorBlob();}
 IAtomicBlobStore& wifiSlot0Blob(){return views_.wifiSlot0Blob();}
 IAtomicBlobStore& wifiSlot1Blob(){return views_.wifiSlot1Blob();}
};
}
#endif
