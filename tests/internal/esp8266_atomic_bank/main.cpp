#include <BlinkerV2/arduino/ports/esp8266/Esp8266AtomicBank.h>
#include <BlinkerV2/core/Crc32.inc>
#include <BlinkerV2/core/SecureMemory.inc>
#include <vector>
#include <cstring>
#include <cstdio>
using namespace blinker;
#define CHECK(x) do{if(!(x))return __LINE__;}while(false)
struct Flash:IEsp8266TaskFlash{
 std::vector<uint8_t>b;int cut=-1,eraseCut=-1;Flash():b(65536,255){}
 Result read(uint32_t a,MutableByteSpan o)override{memcpy(o.data,b.data()+a,o.size);return Result::success();}
 Result eraseSector(uint32_t a)override{memset(b.data()+a,255,eraseCut<0?4096:eraseCut);return eraseCut<0?Result::success():Result::failure(ErrorCode::InternalError);}
 Result write(uint32_t a,ByteView v)override{size_t n=cut<0?v.size:size_t(cut);memcpy(b.data()+a,v.data,n);return n==v.size?Result::success():Result::failure(ErrorCode::InternalError);}};
int main(){Esp8266AtomicBankLayout l={4096,8192,65536,true,{{0,4096},{12288,16384},{16384,20480},{20480,24576},{24576,28672},{28672,65536}}};Flash f;uint8_t v[1024],o[1024];memset(v,7,sizeof v);size_t n;
 Esp8266AtomicBank s(f,l);CHECK(s.load(MutableByteSpan(o,1024),n).code()==ErrorCode::NotConfigured);CHECK(!s.replace(ByteView(v,1024)));CHECK(s.initializeErasedReferenceMedia());CHECK(s.replace(ByteView(v,1024)));auto base=f.b;
 for(int clear=0;clear<2;++clear)for(int cut=0;cut<1044;++cut){f.b=base;f.cut=cut;Esp8266AtomicBank a(f,l);memset(v,9,1024);CHECK(!(clear?a.clear():a.replace(ByteView(v,1024))));CHECK(!a.load(MutableByteSpan(o,1024),n));Esp8266AtomicBank reboot(f,l);auto r=reboot.load(MutableByteSpan(o,1024),n);CHECK(r.code()==ErrorCode::NotFound||(r&&n==1024&&(o[0]==7||o[0]==9)));CHECK(!memcmp(f.b.data(),base.data(),4096));CHECK(!memcmp(f.b.data()+12288,base.data()+12288,65536-12288));}
 f.cut=-1;for(int cut=0;cut<4096;++cut){f.b=base;f.eraseCut=cut;Esp8266AtomicBank a(f,l);CHECK(!a.clear());Esp8266AtomicBank reboot(f,l);CHECK(reboot.load(MutableByteSpan(o,1024),n));CHECK(n==1024&&o[0]==7);}
 l.protectedRanges[0]={0,8192};Esp8266AtomicBank denied(f,l);CHECK(!denied.clear());puts("bank fault simulation PASS");return 0;}
