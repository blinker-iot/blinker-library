# Rows 28/29: existing dual provisioning and Tasks4

Source reference: 07a0c7dbe5c0bac467300e07a399a9f338d7f4cc.
No production changes. Concurrent ESP8266 storage changes belong to another worker
and were neither compiled by this target nor edited here.

The existing Esp32WiFiBLEProduct selects both schemes with
BLINKER_ESP32_PROVISIONING_DUAL=1 and permits Tasks4 with the explicit internal
provisioned/dual task flags. Selecting both single-mode macros is rejected.
The existing authenticated maintenance operation uses kind0x3E/feature29 and
current PlatformAccess Admin/ProvisionNetwork permission; it is optional/default
off. A local transport selector alone is not authorization.

Actual local commands (all exit0):

```
cmake -S tests/internal/esp32_product_provision_switch -B build/row28-29-product-switch-20261216 -A x64
cmake --build build/row28-29-product-switch-20261216 --config Release --target provision_switch --parallel 1
ctest --test-dir build/row28-29-product-switch-20261216 -C Release -R "^actual_product_(roundtrip|original-window|active-to-selected)$" --output-on-failure
```

Three selected tests passed: BLE->SoftAP->BLE in the same Product, active Direct
retirement before selected provisioning, and the original600000ms window expiring
without renewal. The actual production Product/adapter/task graph is compiled;
HAL/manager/clock/blob storage are controlled host ports. Every selected scenario
compares all stored blobs, write/clear counts and overlapping owners against its
baseline. Tasks4 starts with a valid encoded task snapshot.

This reuses the existing implementation and fixture instead of adding a second
switch engine. It proves host composition and snapshot preservation through the
selected lifecycle only. It does not prove radio operation, target linking,
physical power-loss recovery, scheduled output or current phone/board capability.
Row29 still requires a matching firmware plus fresh normal cloud task catalog and
physical persistence evidence; Row28 requires authenticated actual switching on
the selected device. No device/company/account action was performed.

New resource: build/row28-29-product-switch-20261216 (owned local host build,
reconstructable with the commands above; preserve for coordinator review).
