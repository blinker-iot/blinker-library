# Classic ESP32 dual OTA capacity experiment

Offline capacity fixture for a **classic ESP32** with a 4 MiB dual-slot
or 2 MiB single-factory layout. It uses real Wi-Fi, NimBLE,
the dual provisioning profile, four tasks, a software power property, uptime
and the signed OTA receiver. It has no board pin map. This fixture does not
modify the Arduino release, default partition scheme, IDF configuration or any
connected board. Do not install its artifacts.

## Reproduce on Windows

Use Node, Python 3.12 and the trusted retained classic NimBLE reference from
2026-12-08 (recipe `9ce5cebd`, Arduino-ESP32 3.3.11, IDF 5.5.5, Xtensa GCC
14.2). The runner takes two local directories. `$sdk` contains `gcc`,
`build/project`, `build/library` and `build/target-short` including Ninja's
compile database, response files and archives. `$reference` contains
`deps/esp-idf`, the matching component sources and `tools-idf555`. Keep their
original paths since Ninja recorded absolute paths. Use a fresh short output
path without spaces on every run. The runner consumes trusted compiler inputs,
so do not substitute an untrusted build tree.

```powershell
$test = 'tests/arduino/ClassicEsp32DualOta'
python -I -B "$test/test_check.py"
python -I -B "$test/test_task_elf.py"
node "$test/run.cjs" --sdk "$sdk" --reference "$reference" --mode app --output "$newOutput"
```

To audit a retained build without rebuilding or writing into its directory,
run `python -I -B tests/arduino/ClassicEsp32DualOta/check.py --verify-build <directory>`.
It checks both slots in `partitions.bin`, the appended digest of `ota.bin` and
the embedded ELF digest against `ota.elf` before reporting the capacity and
linked functions together. These digests detect mixed files and corruption.
They do not authenticate the source or authorize installation.

For the executable alone, use `--verify-elf <ota.elf>` instead.
This reads the ELF symbol table directly. It requires defined functions in
executable sections for the four-task lifecycle, scheduling, snapshot load and
replace, NVS reads, writes and commit, Wi-Fi/BLE provisioning, signed reception
and the platform signature verifier. A missing or inlined function requires
review of the new build. The normal build still checks the layout, toolchain
and remaining symbols separately. An ELF check cannot establish runtime
behavior, flash persistence or the signature of a particular update.

| Mode | Recompiled inputs | Optimization |
| --- | --- | --- |
| `stock` | All 17 current Blinker implementation files and this main | Inherited `-Og` |
| `app` | Same 18 inputs | `-Oz` on those C++ files |
| `full` | All 1,724 IDF component compilation units including these 18 | `-Oz` on C and C++, assembly flags retained |

The reference target checks the values of all 29 Blinker definitions, keeps the profile checks, TLS,
proof and grant checks, NVS preservation and linker wrappers. The library copy
uses current source, the pinned public server configuration from that target
and a regenerated library identity. The runner rebuilds component archives in
the output directory and retains their member order, including repeated
basenames. It never rebuilds the bootloader, RF blobs, prebuilt toolchain
libraries or generated linker scripts. This is an application rebuild against
a fixed local SDK stage, not a clean SDK bootstrap. The control and app runs
reuse unmodified SDK archives.

The script requires a new output directory. It generates one throwaway P-256
key in memory and a synthetic target. Only the public test policy goes into
the image. The test sketch arms one receiver window on first Wi-Fi connection
to retain that code in the link. A compile guard confines this behavior to
the experimental build. For the 4 MiB layout the host checks the embedded
key and signs/verifies in memory. Nothing is sent. Hashes differ across runs
due to ephemeral keys.
`profile.json` covers source, compiled count, linked symbols, image size and
both application slots. `verification.json` records the host signature check.
Neither receipt verifies a board boot, device signature check, live transfer,
BLE operation, task persistence, rollback or safe migration.

## Classic 2 MiB single-factory compile probe

To check an existing Arduino core against the complete profile, supply the
same three pinned **public** header files under the usual library tree
(`$profile/src/BlinkerV2/arduino/config`). Use an unchanged copy of the
original 149-byte CSV whose SHA-256 is
`d1d1203c76d02e33ea0fffff310fd2cf53ae32a9f7ef92bd5346f8d5c983f023`.
After linking, the probe checks the 2 MiB DIO 40 MHz app header and the
actual 3,072-byte partition binary. Arduino 3.3.11 and IDF 5.5.5 both
generated SHA-256 `cdc538af47591592c06643319fe1337bc480090cfb3795225b3be4e8cfb049ff`
from this CSV, matching the archived single-factory build.
The CSV is read only. The probe never contacts a board or installs an SDK.
Choose a new output directory without spaces.

```powershell
$test = 'tests/arduino/ClassicEsp32DualOta'
node "$test/run.cjs" --factory-probe --cli "$cli" --config "$arduinoYaml" --profile "$profile" --partitions "$csv" --output "$newOutput"
```

The checked build uses Arduino CLI 1.3.1 on Windows, Arduino-ESP32 3.3.11,
ESP32 DIO 40 MHz, PubSubClient 2.8, the classic sketch, the three existing
linker wrappers and a throwaway public OTA policy. The single factory app at
`0x10000` is `0x1e0000` bytes. This layout has **zero OTA slots**. Even a
successful build is a size probe only. The runner never creates an update
package for this layout. See `inputs.json`, `compile.log` and `result.json`.

On the stock classic 3.3.11 SDK the compile failed before linking. Its
`sdkconfig.h` selects Bluedroid and lacks the IDF NimBLE host requested by
`Esp32WiFiBLEProduct.h` and `Esp32NimBle.h`. The missing
`host/ble_gap.h` is consistent with that configuration. This stock SDK
probe produced no image. Defining a preprocessor symbol cannot supply the
host. Use the independent native IDF build below for the 2 MiB measurement.

## Native NimBLE application with the 2 MiB factory layout

Use the retained IDF stage described above. Pass the historical 149-byte
factory CSV to the IDF runner. This path does not use the stock Arduino
SDK. If the original CSV is unavailable, these four ASCII lines with CRLF
terminators reproduce its exact digest. Choose fresh paths for the CSV and
the output.

```powershell
$rows = @(
    '# Name,Type,SubType,Offset,Size,Flags'
    'nvs,data,nvs,0x9000,0x5000,'
    'factory,app,factory,0x10000,0x1E0000,'
    'coredump,data,coredump,0x1F0000,0x10000,'
)
if (Test-Path -LiteralPath $csv) { throw 'Use a new CSV path' }
[IO.File]::WriteAllBytes($csv, [Text.Encoding]::ASCII.GetBytes(($rows -join "`r`n") + "`r`n"))
```

Run with the verified CSV and a fresh output path.

```powershell
node "$test/run.cjs" --sdk "$sdk" --reference "$reference" --mode full --factory-csv "$csv" --output "$newOutput"
python -I -B "$test/check.py" --verify-factory "$newOutput"
```

The factory option requires `--mode full`. It changes only the two flash
size definitions in a private copy of the pinned IDF `sdkconfig.h`. Every
one of the 1,724 compilation commands must select this copy. The native
NimBLE stack, 29 profile definitions and four-task implementation stay
enabled. The 2 MiB ESP32 image and its partition binary are generated
separately by IDF tools. The checker requires the expected SDK header,
partition CSV and binary digests, DIO 40 MHz image header, appended digest,
matching ELF and linked functions. Inspect `factory.bin`, `factory.elf`,
`sizes.log` and `profile.json`. No factory bootloader or signed update
package is produced. The generated linker scripts and precompiled vendor
libraries come from the retained reference.

The ELF checks cover BLE and SoftAP provisioning start and stop, the
four-task product switch, maintenance poll, task list, typed grant
verification, command dispatch, service confirmation, the signed Wi-Fi
receiver and the platform's update partition selection, write and finish
functions. A single-factory layout can contain all those functions and
still have no OTA destination.

## Measurements

### Matched full builds from library source `c8b1032b`

Both runs compiled 1,724 units with `--mode full`, including the
provisioning re-entry changes in `408ec461`. They used the same sketch
and library identity. The verifier matched each binary to its own ELF
and partition table and found all 42 required executable functions.

| Flash layout | Application bytes | Bytes per app region | Free bytes | Free after sector rounding |
| --- | ---: | ---: | ---: | ---: |
| 2 MiB, one factory app | 1,418,096 | 1,966,080 | 547,984 | 544,768 |
| 4 MiB, two optional app slots | 1,418,096 | 1,769,472 | 351,376 | 348,160 |

On 2 MiB, splitting the available space into equal slots gives at most
983,040 bytes per slot, a deficit of 435,056 bytes. The factory layout
has no update destination. On 4 MiB, the original 1,310,720-byte slots
are 107,376 bytes too small. The optional layout below fits both slots.
Check the installed partition table before considering an update.

The 4 MiB run also verified a test packet with an ephemeral key. Both
images are offline fixtures. These checks leave device provisioning,
task recovery after power loss, and booting an updated image unverified.

### Native NimBLE builds from library source `8a6814ed`

Both builds linked the same sketch and library identity. The checks found
all 42 required executable functions in each ELF. The 4 MiB build used
application-only size optimization. The 2 MiB build recompiled the IDF
components too, so the size difference includes optimization effects.

| Layout | Mode | Image bytes | App region bytes | Free bytes | Free after sector rounding |
| --- | --- | ---: | ---: | ---: | ---: |
| 4 MiB optional dual slots, per slot | `app` | 1,539,056 | 1,769,472 | 230,416 | 229,376 |
| 2 MiB single factory | `full` | 1,417,840 | 1,966,080 | 548,240 | 544,768 |

The 4 MiB build exceeds the original 1,310,720-byte slots by 228,336 bytes.
The 2 MiB factory build fits the single app. Preserving NVS and the
coredump region leaves at most 983,040 bytes per equal slot, 434,800 bytes
short of this image. Even two copies of this app alone exceed the entire
2 MiB flash. These are application link and capacity results only. Neither
image is an installation candidate or a live OTA test.

### Earlier 4 MiB comparison

These images use the same historical library identity, source sketch, feature
definitions and SDK inputs. The host verified all three with disposable keys.
IDF rejected both 0x140000 slots for every image. The optional table passed
the IDF size check and the independent two-slot check in every case.

| Mode | Application bytes | Excess over 1.25 MiB | Free per proposed slot | Free after sector rounding |
| --- | ---: | ---: | ---: | ---: |
| `stock` | 1,567,264 | 256,544 | 202,208 | 200,704 |
| `app` | 1,534,864 | 224,144 | 234,608 | 233,472 |
| `full` | 1,413,792 | 103,072 | 355,680 | 352,256 |

Size optimization alone left a 103,072-byte deficit on the original layout.
The optional layout also fits the control build, so it does not require
changing optimization levels. The full build changes code generation across
IDF components and needs separate runtime and timing validation.

## Layout and migration constraints

| Region | Arduino 3.3.11 default offset / size | Optional offset / size |
| --- | --- | --- |
| NVS | 0x9000 / 0x5000 | unchanged |
| OTA metadata | 0xe000 / 0x2000 | unchanged |
| app0 | 0x10000 / 0x140000 | 0x10000 / 0x1b0000 |
| app1 | 0x150000 / 0x140000 | 0x1c0000 / 0x1b0000 |
| SPIFFS | 0x290000 / 0x160000 | 0x370000 / 0x80000 |
| coredump | 0x3f0000 / 0x10000 | unchanged |

The proposed slots are each 1,769,472 bytes. This costs 896 KiB of the default
SPIFFS allocation, leaving 512 KiB. IDF generates the binary partition table
and checks the app size. The independent check requires the exact table,
checksum, classic ESP32 DIO 40 MHz 4 MiB header and room in **both** slots
after sector rounding. These sizes apply only to this build profile. A prior
1.90 MB image has no evidence of fit here.

**Changing layouts requires a separately planned installation.** App0 overlaps
the old app1 and the new app1 overlaps the old filesystem. Normal application
OTA cannot perform this migration. Before any physical change, confirm board
identity and capacity, current partition table and active slot, bootloader,
flash encryption and secure boot requirements. Allow for any additional
signing/padding overhead, preserve a verified full backup and recovery plan,
check filesystem usage and migrate its data. Preserve NVS and explicitly
handle boot selection metadata. Use an authorized board-specific installation
plan and a separate production signing policy. This directory provides no
flash, serial, network or deployment action.
