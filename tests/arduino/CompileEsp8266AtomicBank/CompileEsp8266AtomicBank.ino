// Compile-only NEW 1MiB/48KiB-FS layout. Never a live-board migration recipe.
#include <BlinkerV2/arduino/ports/esp8266/Esp8266Storage.h>
blinker::Esp8266EepromBlobBank selected;
volatile unsigned result;
blinker::Result explicitMigration();
blinker::Result (*volatile maintenanceEntry)()=&explicitMigration;
void setup(){if(!maintenanceEntry)return;result=selected.usesIndependentAtomicBank()?unsigned(selected.begin().code()):unsigned(blinker::ErrorCode::NotConfigured);}
void loop(){}
blinker::Result explicitMigration(){return blinker::esp8266SelectedAtomicStorage().migrateLegacyReadOnly();}
