#ifndef BLINKER_ESP8266_TASK_FLASH_H
#define BLINKER_ESP8266_TASK_FLASH_H
#if !defined(ARDUINO_ARCH_ESP8266)
#error "ESP8266 target required"
#endif
#include <Arduino.h>
#include "Esp8266TaskStorage.h"
#if !defined(BLINKER_INTERNAL_ESP8266_TASK_SECTORS_RESERVED) || BLINKER_INTERNAL_ESP8266_TASK_SECTORS_RESERVED != 1
#error "Explicit reference linker/flash sector reservation required"
#endif
#if !defined(BLINKER_ESP8266_TASK_SLOT0) || !defined(BLINKER_ESP8266_TASK_SLOT1) || !defined(BLINKER_ESP8266_REFERENCE_FLASH_BYTES)
#error "Supply both explicit sector offsets and reference flash size; no device defaults"
#endif
namespace blinker {
extern "C" {
 extern uint32_t _FS_end, _EEPROM_start, _blinker_task_slot0, _blinker_task_slot1;
}
class Esp8266TaskFlash final:public IEsp8266TaskFlash{
 bool layout()const{
  const uintptr_t base=0x40200000U;
  const uintptr_t a=reinterpret_cast<uintptr_t>(&_blinker_task_slot0);
  const uintptr_t b=reinterpret_cast<uintptr_t>(&_blinker_task_slot1);
  return a==base+BLINKER_ESP8266_TASK_SLOT0&&b==base+BLINKER_ESP8266_TASK_SLOT1&&
   reinterpret_cast<uintptr_t>(&_FS_end)<=a&&a+4096<=b&&
   b+4096<=reinterpret_cast<uintptr_t>(&_EEPROM_start);
 }
 bool span(uint32_t at,size_t n)const{return layout()&&ESP.getFlashChipRealSize()==BLINKER_ESP8266_REFERENCE_FLASH_BYTES&&at<=BLINKER_ESP8266_REFERENCE_FLASH_BYTES&&n<=4096&&n<=BLINKER_ESP8266_REFERENCE_FLASH_BYTES-at;}
 bool selected(uint32_t at)const{return at==BLINKER_ESP8266_TASK_SLOT0||at==BLINKER_ESP8266_TASK_SLOT1;}
public:
 Result read(uint32_t at,MutableByteSpan out)override{
  if(!out.data||!selected(at)||!span(at,out.size)||at%4||out.size%4||uintptr_t(out.data)%4)return Result::failure(ErrorCode::InvalidArgument);
  return ESP.flashRead(at,reinterpret_cast<uint32_t*>(out.data),out.size)?Result::success():Result::failure(ErrorCode::InternalError);
 }
 Result eraseSector(uint32_t at)override{
  if(!selected(at)||at%4096||!span(at,4096))return Result::failure(ErrorCode::InvalidArgument);
  return ESP.flashEraseSector(at/4096)?Result::success():Result::failure(ErrorCode::InternalError);
 }
 Result write(uint32_t at,ByteView value)override{
  if(!value.data||!selected(at)||!span(at,value.size)||at%4||value.size%4||uintptr_t(value.data)%4)return Result::failure(ErrorCode::InvalidArgument);
  return ESP.flashWrite(at,const_cast<uint32_t*>(reinterpret_cast<const uint32_t*>(value.data)),value.size)?Result::success():Result::failure(ErrorCode::InternalError);
 }
};
}
#endif
