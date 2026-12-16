# Sheet1 physical24 — UNO R4 cold task recovery increment

Repository qzl-20261215/blinker-library; baseline8090082b32798c02cccf56dd4c6305f5be41209d. Initial worktree clean. Exclusive write set: tests/host/test_uno_r4_task_cold_engine_main.cpp and this UNO-only evidence note. No common entry/storage/ESP implementation, dependency or device was changed.

Existing real RenesasUnoPreferencesBlobBank + RenesasUnoTaskSnapshotBlobStore + TaskSnapshotStore + TaskEngine tests already covered interrupted Countdown, Claimed no replay and before/after-commit failure. The SDK Preferences boundary is simulated, so this is not MCU power-loss proof. No production bug was established in the permitted implementation scope.

New coverage: Interrupted remains interrupted after time is trusted again; persisted Claimed survives repeated cold boots with and without trusted time without callback; a genuinely executed/completed Countdown survives three subsequent cold boots and time-trust changes without a second callback. No task/identity reset is offered as a fix.

Actual verification: CMake3.x configured Visual Studio17 2022/MSVC19.31, Windows SDK10.0.19041.0. Built real core plus blinker_uno_r4_task_cold_engine_tests and blinker_uno_r4_task_storage_tests serially. Baseline2/2 passed; rebuilt the changed cold-engine target, then selected same2 targets:2/2 passed0.21s. No full suite/App build or hardware operation.

Rebuild: cmake -S tests/host -B build/uno-row24-host-20261216; cmake --build build/uno-row24-host-20261216 --config Release --target blinker_uno_r4_task_cold_engine_tests blinker_uno_r4_task_storage_tests -- /m:1; ctest --test-dir build/uno-row24-host-20261216 -C Release -R "^blinker_uno_r4_task_(cold_engine|storage)_tests$" --output-on-failure.

RA4 target link NOT completed this increment. Existing docs/DEVICE_V2_R4_RESTRICTED_TASK_ADMISSION.md:52 specifies the maintained Core1.5.3 recipe; shared12.DeviceV2/.arduino-data/packages/arduino/hardware/renesas_uno currently contains only1.6.0. Matching supported build dependency/profile selection must be coordinated by main; do not patch dependency directories/public entry or bypass reviewed source pins. This host build is not a substitute for the complete RA4 candidate link, provisioning acceptance or physical restart/power recovery. Previous valid target/device receipts remain separate and are not overwritten.

Remaining main handoff: supply/confirm the matching reviewed RA4 recipe+dependencies for the current merged candidate, then one target build; separately assign physical acceptance if needed. Company/GitHub unchanged. Resource increment for main only: build/uno-row24-host-20261216 (rebuildable local host build cache, no device backup) and this repository test/doc update. No new worktree/tool/service.

## Follow-up on production source d975f52d

The matching Core 1.5.3 and GCC 7-2017q4 were present in the Arduino IDE
package cache. The maintained [restricted recipe](DEVICE_V2_R4_RESTRICTED_TASK_ADMISSION.md)
now compiles and links the public development profile and placeholder credentials
for `arduino:renesas_uno:unor4wifi`. This covers manual WiFi, four tasks,
NO_USB, Plain, Small 256 and the fixed power/duty/uptime graph. Both generator
verification passes succeeded, including all 1,686 public file digests after the
link. The generator still records preparation only. The compile log, ELF and
separate local `build/r24/validation.json` record the subsequent offline link.

| Check | Observed result |
|---|---|
| Arduino CLI 1.3.1 | 185,952 of 262,144 program bytes, 17,256 of 32,768 static RAM bytes, 28 additional noinit bytes |
| ELF sections | 185,356 text, 596 data, 16,660 bss, 8 ARM.exidx. The binary contains 185,960 bytes |
| ELF symbols | HeapBase 0x20004388, heap cap 0x20006700, StackTop 0x20007F00, giving 9,080 bytes of heap and 6,144 bytes of stack reservation |
| Build and wiring | All 132 translation units from the stage with forced Config.h and NO_USB. Single Modem, Serial, HeapBoundary and PubSubClient sources, single owner and boundary instances |
| Disassembly | setup calls RPC fault query and heap wrapper. _sbrk_r calls __wrap__sbrk, which calls _sbrk. RPC boundary 1,000 ms and MQTT constructor and stack 361 bytes |
| ELF SHA-256 | `8c069599f585565142f2b05c4c0a7c35017d977f860ab49e50a841775ce3d85f` |
| BIN SHA-256 | `c50e6657c13086c5e124eb33d3d6f9c83f61e65540200d4c917625a004764839` |

Heap span is eight bytes smaller than the earlier 9,088-byte CI example.
The largest reported individual compiler frame was 1,952 bytes. Static sizes
alone cannot establish the nested call stack, fragmentation or runtime headroom.
This build grants no new product, resource or hardware approval.

### Reproduce offline

Use an empty, short output path. Keep the installed SDK and shared libraries
read-only. Use Crypto 0.4.0 and PubSubClient 2.8. The local PubSubClient sources
used CRLF. In a fresh copy containing library.properties and the two src files,
replace only CRLF byte pairs with LF in PubSubClient.cpp and PubSubClient.h.
Confirm the SHA-256 of both files against the existing
`prepare_r4_internal_candidate.DEPENDENCY_SHA256` entries. Stop on any other
difference. No dependency allowlist or prepared output needs editing.

```powershell
# Set $pubsub and $crypto to the reviewed dependency folders.
$packages = "$env:LOCALAPPDATA/Arduino15/packages"
$out = Join-Path $PWD 'build/r24-new/s'
if (Test-Path -LiteralPath $out) { throw 'Choose a fresh stage' }
$params = @('tools/prepare_r4_restricted_release.py',
  '--sdk', "$packages/arduino/hardware/renesas_uno/1.5.3",
  '--pubsub', $pubsub, '--crypto', $crypto,
  '--compiler', "$packages/arduino/tools/arm-none-eabi-gcc/7-2017q4/bin",
  '--builtin-tools', "$packages/builtin/tools",
  '--profile', 'tests/release/development_profile.json', '--output', $out)
python -B @params
if ($LASTEXITCODE) { throw 'Preparation failed' }
python -B @params --verify-only
if ($LASTEXITCODE) { throw 'Stage verification failed' }
$options = (Get-Content "$out/release-plan.json" -Raw | ConvertFrom-Json).cliArguments
if ($options[0] -ne 'compile' -or $options[4] -ne 'arduino:renesas_uno:unor4wifi' -or
    $options -contains '--upload' -or (Test-Path -LiteralPath $options[6])) { throw 'Unexpected plan' }
$env:ARDUINO_UPDATER_ENABLE_NOTIFICATION = 'false'
arduino-cli @options
if ($LASTEXITCODE) { throw 'Compilation failed' }
python -B @params --verify-only
if ($LASTEXITCODE) { throw 'Post-link stage verification failed' }
```

### Cold recovery and remaining scope

The additional cold-engine cases use the 60,000 ms / 10 writes / 30,000 ms
minimum Start / 1,000 ms commit policy. A trusted UTC deadline runs once when
time returns before it is due. A deadline missed without trusted time is not
backfilled. A full four-slot journal containing one weekly and three UTC tasks
survives reboot and clock correction without a duplicate action. The weekly
task fires again the next day. Interrupted completion writes after the action
leave either Claimed or Completed, quarantine the failed owner and never replay
the action across subsequent boots. The SDK Preferences boundary is simulated.

Run the earlier host CMake recipe with these ten targets. All ten passed in
the follow-up Release run.

```text
blinker_uno_r4_task_cold_engine_tests
blinker_uno_r4_task_storage_tests
blinker_renesas_storage_adapter_tests
blinker_renesas_wifi_adapter_tests
blinker_uno_secure_carrier_tests
blinker_uno_wifi_admin_tests
blinker_uno_r4_modem_owner_tests
blinker_uno_r4_modem_rpc_boundary_tests
blinker_uno_r4_heap_boundary_tests
blinker_task_engine_tests
```

The two provisioning extensions in `UnoR4WiFiProduct.h` remain internal and
separate from the compiled profile. `UnoR4SecureCarrierPort.h` requires the
typed Core secure-carrier API v1. `UnoR4WifiAdminExtension.h` requires a
protected Core and bounded ArduinoBLE HCI API v1. The restricted stage
provides neither full integration. Host coverage of each protocol cannot
establish an end-to-end provisioning plus task build. That combination,
physical power-loss recovery and server-side key/scope selection remain open.
No device operation or deployment was performed.

## Missing identity during UNO R4 startup

Both UNO WiFi and BLE products select `RenesasUnoStorageConfig::product()`.
On a clean first boot, the product creates one instance ID. An existing ID,
including a valid legacy journal entry with ID 6, is reused. Changing WiFi,
clearing the network or resetting access leaves that ID in place.

If the instance record is absent, the product checks both physical slots
of each known network, access, task and retired factory record in `bl_v2`.
An identity tombstone or remaining records cause `StateConflict` before
creating a replacement. A damaged record or unreadable modem response
also stops initialization. The product rechecks for records after random
generation and before writing. A valid instance avoids these extra checks.

An older factory installation may have saved only a confirmed WiFi profile.
Keep the storage intact and verify the original board identity and migration
history before recovery. Do not clear Preferences, reassign an ID from a task
or reuse another board's identity. The raw maintenance bank retains its
original installation order. The guard cannot distinguish a completely erased
namespace from unused media.

See the [shared storage regression](../tests/internal/uno_r4_wifi_task_handover/README.md)
for the host and ARM checks.
