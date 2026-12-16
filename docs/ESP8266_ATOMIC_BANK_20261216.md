# Sheet1 row 26: explicit ESP8266 independent storage bank

The old EEPROM format and default backend remain available. They do not gain power-loss atomicity from this change. Select the new backend explicitly with a library-wide force-included board header defining `BLINKER_ESP8266_ATOMIC_STORAGE_LAYOUT_HEADER`; that header supplies `blinker::esp8266SelectedAtomicStorage()` returning one long-lived Esp8266AtomicStorage. Do not define it in the sketch alone. `Esp8266EepromBlobBank::usesIndependentAtomicBank()` reports the actually compiled implementation. All four existing blob accessors route to the same selected owner. No WiFiProduct, public entry or provisioning code is changed.

## Required admission and migration

Declare both independent 4KiB sectors, physical Flash capacity and all six protected ranges (application, OTA, Tasks, filesystem, EEPROM, SDK). Unknown/empty ranges, overlap, alignment or capacity errors refuse before Flash IO. The actual Arduino port also checks current linked FS/EEPROM/Tasks boundaries, sketch size and actual Flash capacity; pointers and lengths are 4B aligned. Missing Tasks linker symbols deliberately prevent enabling an unproved layout.

Use only an independently reviewed board layout. The compile fixture is a NEW synthetic 1MiB/48KiB-FS layout, with bank sectors F7000/F8000 and Tasks F9000/FA000, EEPROM FB000, SDK FC000..100000. It is NOT a migration recipe for an existing 64KiB filesystem. No automatic discovery, sector choice or filesystem shrinking is performed. Existing-board deployment still requires its actual layout and a migration/backup plan.

Under exclusive product ownership BEFORE any old EEPROM user starts:
1. Explicitly admit the newly reserved ERASED bank using `admitErasedBankExplicitly()`. This operation only creates/readbacks a durable empty generation in the new bank, never formats old EEPROM. It is never called by begin or normal product logic. Interrupted admission remains unavailable unless a complete tombstone exists.
2. Call `migrateLegacyReadOnly()`. It physically reads the linked old EEPROM 1024B twice without using EEPROM write/commit, rejects changing data, validates old two-slot metadata/CRC and real DeviceInstanceIdStore/WifiCredentialStore codecs, then copies the complete image into the new bank. Missing/incomplete identity or active network rejects before any migration write.
3. Only after the new bank commits and a full 1024B readback equals the captured original may migration return success. Normal firmware compiled with the selected backend can subsequently begin from that committed image. Unknown/new-bank errors never fall back to old EEPROM. Retain original media and recovery evidence. Older firmware selecting old EEPROM must not be used after cutover because it contains an intentionally preserved historical snapshot.

Low-level `migrateLegacySnapshot` accepts an already exclusively captured 1024B old image and follows the same validation/commit/readback. A failed instance cannot retry or report durability by rereading; reconstruct only after the physical port is independently settled. A reset during migration exposes either the admitted empty bank (normal begin refuses) or the complete migrated image. All later blob mutations commit the complete bank into the inactive physical sector. No write is sent to old EEPROM. Repeated begin on a healthy owner is idempotent; copying storage owners is disabled.

## Reproduction

Host: configure tests/internal/esp8266_atomic_bank with `BLINKER_ATOMIC_BANK_CORE_LIBRARY` pointing to the matching local portable core library; build Release and ctest. This uses the real old Esp8266Storage implementation with a synthetic EEPROM receiver to create legacy bytes, and the real identity/network codecs. It does not use a replacement repository/model codec.

Target: `python -I -B tools/check_esp8266_atomic_bank.py` compiles the explicit test assembly with installed ESP8266 Core3.1.2, jobs1, isolated output/user/cache. It never invokes upload, initialization or migration. The compile sketch calls only read-only begin and retains a callable migration function in ELF; runtime maintenance is not executed. Target compile checks source hashes, fixed linker symbols and the live migration symbol. Earlier diagnostic outputs remain separate and do not establish final success.

No physical board, power removal, installation, company deployment or GitHub push is covered by host/target compilation. Root owns resource registration and the shared task table.

### Legacy migration precondition (December 17)

Only the first empty admission record in slot zero and an otherwise erased pair of sectors are eligible for migration. A subsequent clear and a partially written second sector can both look empty through the public read interface. Neither permits importing the old identity. An interrupted migration with incomplete flash data requires an explicit recovery decision before any further write. The migration fixture compares all media bytes and counts erase and write calls in both refusal cases.
