#define ARDUINO_ARCH_ESP8266 1
#include "EEPROM.h"
TestEEPROM EEPROM;
#include <BlinkerV2/arduino/ports/esp8266/Esp8266Storage.inc>
#include <BlinkerV2/arduino/ports/esp8266/Esp8266AtomicBlobBank.h>
#include <vector>
#include <cstdio>
using namespace blinker;
#define CHECK(x) do{if(!(x)){printf("FAIL line %d\n",__LINE__);return 1;}}while(false)
struct Random:IRandom{Result fill(MutableByteSpan o)override{for(size_t i=0;i<o.size;++i)o.data[i]=uint8_t(i+1);return Result::success();}};
struct Flash:IEsp8266TaskFlash{std::vector<uint8_t>b;int cut=-1,eraseCut=-1;Flash():b(65536,255){}Result read(uint32_t a,MutableByteSpan o)override{memcpy(o.data,b.data()+a,o.size);return Result::success();}Result eraseSector(uint32_t a)override{memset(b.data()+a,255,eraseCut<0?4096:eraseCut);return eraseCut<0?Result::success():Result::failure(ErrorCode::InternalError);}Result write(uint32_t a,ByteView v)override{size_t n=cut<0?v.size:size_t(cut);memcpy(b.data()+a,v.data,n);return n==v.size?Result::success():Result::failure(ErrorCode::InternalError);}};
int main(){Esp8266EepromBlobBank old;CHECK(old.begin());Random random;DeviceInstanceId id;DeviceInstanceIdStore ids(old.deviceInstanceBlob());CHECK(ids.loadOrCreate(random,id));WifiCredentialStoreConfig cfg;cfg.allowPlainFlash=true;WifiCredentialStore wifi(old.wifiSelectorBlob(),old.wifiSlot0Blob(),old.wifiSlot1Blob(),cfg);CHECK(wifi.begin());const uint8_t ssid[]="synthetic",pass[]="synthetic-password";WifiNetworkConfig net;net.ssid=ByteView(ssid,sizeof(ssid)-1);net.credential=ByteView(pass,sizeof(pass)-1);net.authentication=WifiAuthentication::Wpa2Personal;CHECK(wifi.commit(net));uint8_t original[1024];memcpy(original,EEPROM.bytes,1024);unsigned commits=EEPROM.commits;
 Esp8266AtomicBankLayout layout={4096,8192,65536,true,{{0,4096},{12288,16384},{16384,20480},{20480,24576},{24576,28672},{28672,65536}}};Flash f;Esp8266AtomicBank raw(f,layout);CHECK(raw.initializeErasedReferenceMedia());auto empty=f.b;
 // Both cases read as NotFound, but neither is a fresh destination. An
 // erase of an already blank prefix would be invisible in a byte comparison.
 struct ObservedFlash final : Flash {
     unsigned erases = 0, writes = 0;
     Result eraseSector(uint32_t address) override {
         ++erases;
         return Flash::eraseSector(address);
     }
     Result write(uint32_t address, ByteView data) override {
         ++writes;
         return Flash::write(address, data);
     }
 };
 const auto rejectsMigration = [&](const char* scenario, const std::vector<uint8_t>& bytes) {
     ObservedFlash media;
     media.b = bytes;
     Esp8266AtomicBank bank(media, layout);
     Esp8266AtomicBlobBank destination(bank);
     const Result result = destination.migrateLegacySnapshot(ByteView(original, sizeof original));
     const bool unchanged = media.b == bytes;
     std::printf("%s: accepted=%d erases=%u writes=%u unchanged=%d\n",
                 scenario, result.ok(), media.erases, media.writes, unchanged);
     return !result && !media.erases && !media.writes && unchanged;
 };
 auto dirty = empty;
 dirty[layout.slot1 + Esp8266AtomicBank::sectorSize - 1] = 0x42;
 const bool dirtyRejected = rejectsMigration("dirty inactive tail", dirty);
 CHECK(raw.clear());
 const bool clearRejected = rejectsMigration("later tombstone", f.b);
 CHECK(dirtyRejected && clearRejected);
 CHECK(!memcmp(original, EEPROM.bytes, sizeof original) && commits == EEPROM.commits);
 for(int cut=0;cut<1044;++cut){f.b=empty;f.cut=cut;Esp8266AtomicBank a(f,layout);Esp8266AtomicBlobBank migration(a);CHECK(!migration.migrateLegacySnapshot(ByteView(original,1024)));Esp8266AtomicBank reopened(f,layout);Esp8266AtomicBlobBank view(reopened);Result r=view.begin();if(r){DeviceInstanceId recovered;DeviceInstanceIdStore store(view.deviceInstanceBlob());CHECK(store.load(recovered));WifiCredentialStore restored(view.wifiSelectorBlob(),view.wifiSlot0Blob(),view.wifiSlot1Blob(),cfg);CHECK(restored.begin());WifiCredentialProfile p;CHECK(restored.load(p));CHECK(p.ssidLength==sizeof(ssid)-1&&!memcmp(p.ssid,ssid,p.ssidLength));}CHECK(!memcmp(original,EEPROM.bytes,1024)&&commits==EEPROM.commits);}
 f.cut=-1;
 for(int cut=0;cut<4096;++cut){f.b=empty;f.eraseCut=cut;Esp8266AtomicBank ar(f,layout);Esp8266AtomicBlobBank v(ar);CHECK(!v.migrateLegacySnapshot(ByteView(original,1024)));Esp8266AtomicBank rr(f,layout);Esp8266AtomicBlobBank reopened(rr);CHECK(!reopened.begin());CHECK(!memcmp(original,EEPROM.bytes,1024)&&commits==EEPROM.commits);}
 f.eraseCut=-1;
 uint8_t corrupt[1024];memcpy(corrupt,original,1024);corrupt[0]^=1;f.b=empty;auto unchanged=f.b;Esp8266AtomicBank rejectedRaw(f,layout);Esp8266AtomicBlobBank rejected(rejectedRaw);CHECK(!rejected.migrateLegacySnapshot(ByteView(corrupt,1024)));CHECK(f.b==unchanged);
 memcpy(corrupt,original,1024);corrupt[16]^=1;uint32_t innerCrc=computeCrc32(ByteView(corrupt+16,DeviceInstanceIdStore::serializedSize));for(unsigned i=0;i<4;++i)corrupt[12+i]=uint8_t(innerCrc>>(8*i));f.b=empty;unchanged=f.b;Esp8266AtomicBank malformedRaw(f,layout);Esp8266AtomicBlobBank malformed(malformedRaw);CHECK(!malformed.migrateLegacySnapshot(ByteView(corrupt,1024)));CHECK(f.b==unchanged);
 f.cut=-1;f.b=empty;Esp8266AtomicBank a(f,layout);Esp8266AtomicBlobBank view(a);CHECK(view.migrateLegacySnapshot(ByteView(original,1024)));CHECK(view.begin());CHECK(view.begin());CHECK(!view.migrateLegacySnapshot(ByteView(original,1024)));auto migrated=f.b;
 for(int cut=0;cut<1044;++cut){f.b=migrated;f.cut=cut;Esp8266AtomicBank a1(f,layout);Esp8266AtomicBlobBank v(a1);CHECK(v.begin());CHECK(!v.wifiSlot0Blob().clear());Esp8266AtomicBank a2(f,layout);Esp8266AtomicBlobBank reboot(a2);CHECK(reboot.begin());uint8_t bytes[116];size_t n;auto r=reboot.wifiSlot0Blob().load(MutableByteSpan(bytes,116),n);CHECK(r||r.code()==ErrorCode::NotFound);}
 puts("real legacy codec: migration 1044 writes/4096 erases, post-switch 1044 writes, invalid source zero mutation PASS");return 0;}
