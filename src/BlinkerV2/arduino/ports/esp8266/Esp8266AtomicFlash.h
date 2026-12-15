#ifndef BLINKER_ESP8266_ATOMIC_FLASH_H
#define BLINKER_ESP8266_ATOMIC_FLASH_H
#if !defined(ARDUINO_ARCH_ESP8266)
#error ESP8266_required
#endif
#include <Arduino.h>
#include "Esp8266AtomicBank.h"
namespace blinker {
extern "C" {extern uint32_t _FS_start,_FS_end,_EEPROM_start,_blinker_task_slot0,_blinker_task_slot1;}
class Esp8266AtomicFlash final:public IEsp8266TaskFlash {
 Esp8266AtomicBankLayout l_;
 static uint32_t physical(const uint32_t*p){return uint32_t(reinterpret_cast<uintptr_t>(p)-0x40200000U);}
 bool allowed(uint32_t a,size_t n)const{
  if(!l_.valid()||ESP.getFlashChipRealSize()!=l_.flashBytes||n>4096||a>l_.flashBytes-n||(a!=l_.slot0&&a!=l_.slot1))return false;
  const Esp8266BankRange* r=l_.protectedRanges;
  return r[0].start==0&&r[0].end>=ESP.getSketchSize()&&
   r[1].start==0&&r[1].end>=physical(&_FS_start)&&
   r[2].start<=physical(&_blinker_task_slot0)&&r[2].end>=physical(&_blinker_task_slot1)+4096&&
   r[3].start==physical(&_FS_start)&&r[3].end==physical(&_FS_end)&&
   r[4].start==physical(&_EEPROM_start)&&r[4].end>=r[4].start+4096&&
   r[5].start<=l_.flashBytes-16384&&r[5].end==l_.flashBytes;
 }
public:explicit Esp8266AtomicFlash(Esp8266AtomicBankLayout layout):l_(layout){}
 Result readLegacy(MutableByteSpan o){if(!o.data||o.size!=1024||uintptr_t(o.data)%4||!allowed(l_.slot0,4096))return Result::failure(ErrorCode::InvalidArgument);return ESP.flashRead(physical(&_EEPROM_start),reinterpret_cast<uint32_t*>(o.data),1024)?Result::success():Result::failure(ErrorCode::InternalError);}
 Result read(uint32_t a,MutableByteSpan o)override{if(!o.data||uintptr_t(o.data)%4||o.size%4||!allowed(a,o.size))return Result::failure(ErrorCode::InvalidArgument);return ESP.flashRead(a,reinterpret_cast<uint32_t*>(o.data),o.size)?Result::success():Result::failure(ErrorCode::InternalError);}
 Result eraseSector(uint32_t a)override{if(a%4096||!allowed(a,4096))return Result::failure(ErrorCode::InvalidArgument);return ESP.flashEraseSector(a/4096)?Result::success():Result::failure(ErrorCode::InternalError);}
 Result write(uint32_t a,ByteView v)override{if(!v.data||uintptr_t(v.data)%4||v.size%4||!allowed(a,v.size))return Result::failure(ErrorCode::InvalidArgument);return ESP.flashWrite(a,const_cast<uint32_t*>(reinterpret_cast<const uint32_t*>(v.data)),v.size)?Result::success():Result::failure(ErrorCode::InternalError);}
};
}
#endif
