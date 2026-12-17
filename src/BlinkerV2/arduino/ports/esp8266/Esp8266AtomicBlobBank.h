#ifndef BLINKER_ESP8266_ATOMIC_BLOB_BANK_H
#define BLINKER_ESP8266_ATOMIC_BLOB_BANK_H
#include "Esp8266AtomicBank.h"
#include "../../../identity/DeviceInstanceIdStore.h"
#include "../../../provisioning/WifiCredentialStore.h"
namespace blinker {
// Caller reads the ORIGINAL 1024 EEPROM bytes without modification. Migration
// is explicit and requires a previously admitted empty destination bank.
class Esp8266AtomicBlobBank {
 class View:public IAtomicBlobStore {
  Esp8266AtomicBlobBank& b;size_t id;
 public:View(Esp8266AtomicBlobBank& bank,size_t i):b(bank),id(i){}
  Result load(MutableByteSpan o,size_t& n)override{return b.load(id,o,n);}
  Result replace(ByteView v)override{return b.update(id,v,false);}
  Result clear()override{return b.update(id,ByteView(),true);}
  StorageProtection protection()const override{return StorageProtection::PlainFlash;}
 };
 Esp8266AtomicBank& bank_;alignas(4) uint8_t image_[1024];bool ready_,failed_;
 View instance_,selector_,profile0_,profile1_;
 static uint16_t u16(const uint8_t*p){return uint16_t(p[0])|uint16_t(p[1])<<8;}
 static uint32_t u32(const uint8_t*p){return uint32_t(p[0])|uint32_t(p[1])<<8|uint32_t(p[2])<<16|uint32_t(p[3])<<24;}
 static void put(uint8_t*p,uint32_t n){for(unsigned i=0;i<4;++i)p[i]=uint8_t(n>>(8*i));}
 static size_t cap(size_t id){return id==0?DeviceInstanceIdStore::serializedSize:id==1?WifiCredentialStore::serializedSelectorSize:WifiCredentialStore::serializedProfileSize;}
 static size_t offset(size_t id){size_t n=0;for(size_t i=0;i<id;++i)n+=2*(16+cap(i));return n;}
 static bool blank(const uint8_t*p,size_t n){for(size_t i=0;i<n;++i)if(p[i]!=255)return false;return true;}
 // First identify every record the old Esp8266EepromBlobBank could select.
 // Treating a readable but unsupported tombstone as a missing slot would
 // silently resurrect the previous identity or Wi-Fi credentials.
 bool legacyReadable(size_t id,const uint8_t*p)const{
  const size_t n=u16(p+8);
  if(p[0]!=0xb2||p[1]!=0xe6||p[2]!=1)return false;
  if(p[3]==2)return n==0&&u32(p+12)==0;
  return p[3]==1&&n>0&&n<=cap(id)&&u32(p+12)==computeCrc32(ByteView(p+16,n));
 }
 bool admissible(size_t id,const uint8_t*p)const{
  return u32(p+4)!=0&&p[10]==0&&p[11]==0&&(p[3]==2||u16(p+8)==cap(id));
 }
 Result select(size_t id,const uint8_t*& p)const{
  const uint8_t*a=image_+offset(id),*b=a+16+cap(id);p=nullptr;
  const bool x=legacyReadable(id,a),y=legacyReadable(id,b);
  if(!x&&!y)return Result::failure(blank(a,2*(16+cap(id)))?ErrorCode::NotFound:ErrorCode::InvalidEncoding);
  if((x&&!admissible(id,a))||(y&&!admissible(id,b)))return Result::failure(ErrorCode::InvalidEncoding);
  const uint32_t left=u32(a+4),right=u32(b+4);
  // Legacy updates alternate slots and increment by one. Their CRC covers
  // only payload bytes, so a damaged sequence can reverse the apparent order.
  if(x&&y){
   if(left==right){
    if(memcmp(a,b,16+cap(id)))return Result::failure(ErrorCode::InvalidEncoding);
   }else if(left+1U!=right&&right+1U!=left)return Result::failure(ErrorCode::InvalidEncoding);
  }
  p=y&&(!x||right>left)?b:a;return Result::success();
 }
 Result validate()const{for(size_t i=0;i<4;++i){const uint8_t*p;Result r=select(i,p);if(!r&&(i==0||r.code()!=ErrorCode::NotFound))return Result::failure(ErrorCode::InvalidEncoding);}return Result::success();}
 Result validateLogical(){
  Result r=validate();if(!r)return r;
  const bool previous=ready_;ready_=true;
  DeviceInstanceId id;DeviceInstanceIdStore ids(instance_);r=ids.load(id);
  WifiCredentialStoreConfig config;config.allowPlainFlash=true;
  WifiCredentialStore wifi(selector_,profile0_,profile1_,config);WifiCredentialProfile profile;
  if(r)r=wifi.begin();if(r)r=wifi.load(profile);
  clearWifiCredentialProfile(profile);wifi.end();ready_=previous;return r;
 }
 Result readImage(size_t id,MutableByteSpan o,size_t& n)const{n=0;const uint8_t*p;Result r=select(id,p);if(!r)return r;if(p[3]==2)return Result::failure(ErrorCode::NotFound);n=u16(p+8);if(!o.data||o.size<n){n=0;return Result::failure(ErrorCode::BufferTooSmall);}memcpy(o.data,p+16,n);return Result::success();}
 Result load(size_t id,MutableByteSpan o,size_t& n){
  n=0;if(!ready_||failed_)return Result::failure(ErrorCode::NotConfigured);
  return readImage(id,o,n);
 }
 static void encode(uint8_t*p,size_t id,uint32_t generation,ByteView value,bool clear){
  memset(p,255,16+cap(id));p[0]=0xb2;p[1]=0xe6;p[2]=1;p[3]=clear?2:1;
  put(p+4,generation);p[8]=uint8_t(value.size);p[9]=uint8_t(value.size>>8);p[10]=p[11]=0;
  put(p+12,clear?0:computeCrc32(value));if(value.size)memcpy(p+16,value.data,value.size);
 }
 // Private, single-write RAM views for the real identity and Wi-Fi codecs.
 // Nothing is published through the normal views until BOTH have succeeded.
 class FirstSlot final:public IAtomicBlobStore {
  Esp8266AtomicBlobBank& owner_;size_t id_;
 public:
  FirstSlot(Esp8266AtomicBlobBank& owner,size_t id):owner_(owner),id_(id){}
  Result load(MutableByteSpan o,size_t& n)override{return owner_.readImage(id_,o,n);}
  Result replace(ByteView v)override{
   uint8_t*p=owner_.image_+offset(id_);
   if(!v.data||v.size!=cap(id_)||!blank(p,2*(16+cap(id_))))return Result::failure(ErrorCode::StateConflict);
   encode(p,id_,1,v,false);return Result::success();
  }
  Result clear()override{return Result::failure(ErrorCode::StateConflict);}
  StorageProtection protection()const override{return StorageProtection::PlainFlash;}
 };
 Result stageFirstNetwork(IRandom& random,const WifiNetworkConfig& network){
  memset(image_,255,sizeof image_);
  FirstSlot id(*this,0),selector(*this,1),a(*this,2),b(*this,3);
  DeviceInstanceId instance;
  Result r=DeviceInstanceIdStore(id).loadOrCreate(random,instance);
  WifiCredentialStoreConfig config;config.allowPlainFlash=true;
  WifiCredentialStore wifi(selector,a,b,config);
  if(r)r=wifi.begin();
  if(r)r=wifi.verifyInitialNetworkEmpty();
  if(r)r=wifi.commit(network);
  wifi.end();return r;
 }
 Result update(size_t id,ByteView value,bool clear){
  if(!ready_||failed_)return Result::failure(ErrorCode::NotConfigured);
  if((!clear&&(!value.data||!value.size))||(!clear&&value.size!=cap(id)))return Result::failure(ErrorCode::InvalidArgument);
  const uint8_t*old;Result r=select(id,old);if(!r&&r.code()!=ErrorCode::NotFound)return r;
  uint32_t gen=old?u32(old+4):0;if(gen==0xffffffffU)return Result::failure(ErrorCode::StateConflict);
  uint8_t*a=image_+offset(id),*p=old==a?a+16+cap(id):a;encode(p,id,gen+1,value,clear);
  failed_=true;r=bank_.replace(ByteView(image_,sizeof image_));if(r)failed_=false;return r;
 }
public:
 explicit Esp8266AtomicBlobBank(Esp8266AtomicBank& bank):bank_(bank),image_(),ready_(false),failed_(false),instance_(*this,0),selector_(*this,1),profile0_(*this,2),profile1_(*this,3){}
 Result begin(){if(failed_)return Result::failure(ErrorCode::StateConflict);if(ready_)return Result::success();size_t n=0;Result r=bank_.load(MutableByteSpan(image_,1024),n);if(!r)return r;if(n!=1024)return Result::failure(ErrorCode::InvalidEncoding);r=validate();if(r)ready_=true;return r;}
 // Only after exclusive layout, legacy sector, task media and station checks.
 // Never invoked by begin(), migration, or the default EEPROM path.
 Result installVerifiedFirstNetwork(IRandom& random,const WifiNetworkConfig& network){
  if(ready_||failed_||network.authentication!=WifiAuthentication::Wpa2Personal)
   return Result::failure(ErrorCode::StateConflict);
  Result r=bank_.requireFreshAdmission();if(!r)return r;
  failed_=true;r=stageFirstNetwork(random,network);
  if(r){failed_=false;r=validateLogical();failed_=true;}
  if(r)r=bank_.requireFreshAdmission();
  // replace() includes an exact readback of the whole physical record.
  if(r)r=bank_.replace(ByteView(image_,sizeof image_));
  if(!r){secureZero(MutableByteSpan(image_,sizeof image_));return r;}
  failed_=false;ready_=true;return Result::success();
 }
 Result migrateLegacySnapshot(ByteView original){
  if(ready_||failed_||!original.data||original.size!=1024)return Result::failure(ErrorCode::InvalidArgument);
  // NotFound includes later clears and torn writes. Only the original
  // admission record and two otherwise erased sectors permit migration.
  Result r=bank_.requireFreshAdmission();if(!r)return r;
  memcpy(image_,original.data,1024);r=validateLogical();if(!r)return r;failed_=true;r=bank_.replace(ByteView(image_,1024));if(!r)return r;
  size_t n=0;r=bank_.load(MutableByteSpan(image_,1024),n);if(!r||n!=1024||memcmp(image_,original.data,1024))return Result::failure(ErrorCode::InvalidEncoding);
  failed_=false;ready_=true;return Result::success();
 }
 Esp8266AtomicBlobBank(const Esp8266AtomicBlobBank&)=delete;
 Esp8266AtomicBlobBank& operator=(const Esp8266AtomicBlobBank&)=delete;
 IAtomicBlobStore& deviceInstanceBlob(){return instance_;}IAtomicBlobStore& wifiSelectorBlob(){return selector_;}IAtomicBlobStore& wifiSlot0Blob(){return profile0_;}IAtomicBlobStore& wifiSlot1Blob(){return profile1_;}
};
}
#endif
