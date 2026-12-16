#ifndef BLINKER_ESP8266_TASK_STORAGE_H
#define BLINKER_ESP8266_TASK_STORAGE_H
#include "../../../interface/IAtomicBlobStore.h"
#include "../../../core/Crc32.h"
#include "../../../core/SecureMemory.h"
#include "../../../runtime/TaskSnapshotStore.h"
#include <cstring>
#include <memory>
#include <new>
namespace blinker {
// Caller must reserve BOTH sectors outside app/OTA/FS/EEPROM/SDK system data.
// No device geometry/default address is inferred by this interface.
class IEsp8266TaskFlash {
public:
 virtual ~IEsp8266TaskFlash(){}
 virtual Result read(uint32_t address,MutableByteSpan out)=0;
 virtual Result eraseSector(uint32_t address)=0;
 virtual Result write(uint32_t address,ByteView bytes)=0;
};
namespace esp8266_storage_detail {
// Admission erases whole sectors. An empty record prefix alone says nothing
// about a previous filesystem or an interrupted erase in the remaining bytes.
// Both hardware ports accept aligned reads at the slot base only. Reuse one
// transient sector off the ESP8266 stack. The only non-erased bytes allowed
// on first setup are the exact 20 bytes of the validated admission record.
inline Result requireErasedPair(IEsp8266TaskFlash& flash, uint32_t first, uint32_t second,
                                const uint8_t* admission = nullptr) {
    std::unique_ptr<uint32_t[]> words(new (std::nothrow) uint32_t[1024]);
    if (!words) return Result::failure(ErrorCode::CapacityExceeded);
    const uint32_t slots[] = {first, second};
    MutableByteSpan buffer(reinterpret_cast<uint8_t*>(words.get()), 4096);
    Result result;
    for (uint32_t address : slots) {
        result = flash.read(address, buffer);
        if (!result) break;
        const bool admitted = admission && address == first;
        if (admitted && std::memcmp(buffer.data, admission, 20)) {
            result = Result::failure(ErrorCode::StateConflict);
            break;
        }
        for (size_t i = admitted ? 5 : 0; i < 1024; ++i) {
            if (words[i] != UINT32_MAX) {
                result = Result::failure(ErrorCode::InvalidEncoding);
                break;
            }
        }
        if (!result) break;
    }
    secureZero(buffer);
    return result;
}
}
struct Esp8266TaskReferenceLayout {
 uint32_t slot0,slot1,flashBytes;bool explicitlyReserved;
 Esp8266TaskReferenceLayout(uint32_t a,uint32_t b,uint32_t total,bool reserved)
 :slot0(a),slot1(b),flashBytes(total),explicitlyReserved(reserved){}
};
class Esp8266TaskSnapshotBlobStore final:public IAtomicBlobStore {
public:
 enum:size_t { sectorSize=4096,maximumSnapshotSize=128+4*128+4,recordSize=maximumSnapshotSize+20 };
 Esp8266TaskSnapshotBlobStore(IEsp8266TaskFlash& flash,Esp8266TaskReferenceLayout layout)
 :flash_(flash),layout_(layout),a_(),b_(),encoded_(),busy_(false),failed_(false){}
 Result load(MutableByteSpan output,size_t& written)override{
  written=0;Guard g(*this);if(!g.ok)return fail(ErrorCode::StateConflict);
  int selected=-1;uint32_t generation=0;size_t length=0;Result r=select(selected,generation,length);
  if(!r)return r;if(selected<0)return fail(ErrorCode::NotConfigured);if(length==0)return fail(ErrorCode::NotFound);
  if(!output.data)return fail(ErrorCode::InvalidArgument);if(output.size<length)return fail(ErrorCode::BufferTooSmall);std::memcpy(output.data,(selected?a_:b_)+16,length);written=length;return Result::success();
 }
 Result replace(ByteView value)override{
  if(!value.data||value.empty()||value.size>maximumSnapshotSize)return fail(ErrorCode::InvalidArgument);
  return commit(value);
 }
 Result clear()override{return commit(ByteView());}
 // Separate manufacturing/reference-media admission, never invoked by the
 // product, begin(), load(), replace() or clear(). Interrupted admission is
 // NOT an admitted empty store and must not be retried by business code.
 Result initializeErasedReferenceMedia(){return commit(ByteView(),true);}
 // NotFound alone also covers later clears and a torn inactive record.
 Result requireFreshAdmission(){
  Guard g(*this);if(!g.ok)return fail(ErrorCode::StateConflict);
  int slot=-1;uint32_t gen=0;size_t len=0;Result r=select(slot,gen,len);
  if(!r)return r;
  if(slot!=0||gen!=1||len!=0)return fail(ErrorCode::StateConflict);
  return esp8266_storage_detail::requireErasedPair(flash_,layout_.slot0,layout_.slot1,b_);
 }
 StorageProtection protection()const override{return StorageProtection::PlainFlash;}
private:
 struct Guard{Esp8266TaskSnapshotBlobStore& s;bool ok;Guard(Esp8266TaskSnapshotBlobStore& v):s(v),ok(!v.busy_&&!v.failed_&&v.validLayout()){if(ok)s.busy_=true;}~Guard(){if(ok)s.busy_=false;}};
 static Result fail(ErrorCode c){return Result::failure(c);}
 bool validLayout()const{return layout_.explicitlyReserved&&layout_.slot0%sectorSize==0&&layout_.slot1%sectorSize==0&&layout_.slot0!=layout_.slot1&&layout_.flashBytes>=sectorSize&&layout_.slot0<=layout_.flashBytes-sectorSize&&layout_.slot1<=layout_.flashBytes-sectorSize;}
 static uint32_t get(const uint8_t*p){return uint32_t(p[0])<<24|uint32_t(p[1])<<16|uint32_t(p[2])<<8|p[3];}
 static void put(uint8_t* p, uint32_t v) {
  p[0] = static_cast<uint8_t>(v >> 24);
  p[1] = static_cast<uint8_t>(v >> 16);
  p[2] = static_cast<uint8_t>(v >> 8);
  p[3] = static_cast<uint8_t>(v);
 }
 static bool blank(const uint8_t*p){for(size_t i=0;i<recordSize;++i)if(p[i]!=255)return false;return true;}
 static bool valid(const uint8_t*p){const size_t n=get(p+12);return get(p)==0x42545431&&p[4]==1&&p[5]<=1&&p[6]==0&&p[7]==0&&get(p+8)>0&&n<=maximumSnapshotSize&&((p[5]==1)==(n==0))&&get(p+16+n)==computeCrc32(ByteView(p,16+n));}
 Result select(int& slot,uint32_t& generation,size_t& length){
  // a_ is slot1, b_ slot0, preserving direct slot-index selection below.
  Result r=flash_.read(layout_.slot0,MutableByteSpan(b_,recordSize));if(!r)return r;
  r=flash_.read(layout_.slot1,MutableByteSpan(a_,recordSize));if(!r)return r;
  const bool x=valid(b_),y=valid(a_);if(!x&&!y){if(blank(a_)&&blank(b_)){slot=-1;generation=0;length=0;return Result::success();}return fail(ErrorCode::InvalidEncoding);}
  if(x&&y&&get(a_+8)==get(b_+8)&&std::memcmp(a_,b_,recordSize)!=0)return fail(ErrorCode::InvalidEncoding);
  slot=y&&(!x||get(a_+8)>get(b_+8))?1:0;const uint8_t*p=slot?a_:b_;generation=get(p+8);length=get(p+12);return Result::success();
 }
 Result commit(ByteView value,bool initialize=false){
  Guard g(*this);if(!g.ok)return fail(ErrorCode::StateConflict);int selected=-1;uint32_t generation=0;size_t oldLength=0;
  Result r=select(selected,generation,oldLength);if(!r)return r;
  if(initialize ? selected>=0 : selected<0)return fail(ErrorCode::NotConfigured);
  if(initialize){r=esp8266_storage_detail::requireErasedPair(flash_,layout_.slot0,layout_.slot1);if(!r)return r;}
  if(generation==0xffffffffU)return fail(ErrorCode::StateConflict);
  std::memset(encoded_,255,sizeof encoded_);put(encoded_,0x42545431);encoded_[4]=1;encoded_[5]=value.empty()?1:0;encoded_[6]=encoded_[7]=0;put(encoded_+8,generation+1);put(encoded_+12,uint32_t(value.size));
  if(value.size)std::memcpy(encoded_+16,value.data,value.size);put(encoded_+16+value.size,computeCrc32(ByteView(encoded_,16+value.size)));
  const uint32_t target=selected==0?layout_.slot1:layout_.slot0;failed_=true;
  r=flash_.eraseSector(target);if(!r)return r;r=flash_.write(target,ByteView(encoded_,recordSize));if(!r)return r;
  r=flash_.read(target,MutableByteSpan(a_,recordSize));if(!r)return r;
  if(std::memcmp(a_,encoded_,recordSize)!=0||!valid(a_))return fail(ErrorCode::InvalidEncoding);
  failed_=false;return Result::success();
 }
 IEsp8266TaskFlash&flash_;Esp8266TaskReferenceLayout layout_;
 alignas(4) uint8_t a_[recordSize],b_[recordSize],encoded_[recordSize];
 bool busy_,failed_;
};
}
#endif
