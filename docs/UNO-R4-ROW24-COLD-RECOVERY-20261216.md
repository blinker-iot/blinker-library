# Sheet1 physical24 — UNO R4 cold task recovery increment

Repository qzl-20261215/blinker-library; baseline8090082b32798c02cccf56dd4c6305f5be41209d. Initial worktree clean. Exclusive write set: tests/host/test_uno_r4_task_cold_engine_main.cpp and this UNO-only evidence note. No common entry/storage/ESP implementation, dependency or device was changed.

Existing real RenesasUnoPreferencesBlobBank + RenesasUnoTaskSnapshotBlobStore + TaskSnapshotStore + TaskEngine tests already covered interrupted Countdown, Claimed no replay and before/after-commit failure. The SDK Preferences boundary is simulated, so this is not MCU power-loss proof. No production bug was established in the permitted implementation scope.

New coverage: Interrupted remains interrupted after time is trusted again; persisted Claimed survives repeated cold boots with and without trusted time without callback; a genuinely executed/completed Countdown survives three subsequent cold boots and time-trust changes without a second callback. No task/identity reset is offered as a fix.

Actual verification: CMake3.x configured Visual Studio17 2022/MSVC19.31, Windows SDK10.0.19041.0. Built real core plus blinker_uno_r4_task_cold_engine_tests and blinker_uno_r4_task_storage_tests serially. Baseline2/2 passed; rebuilt the changed cold-engine target, then selected same2 targets:2/2 passed0.21s. No full suite/App build or hardware operation.

Rebuild: cmake -S tests/host -B build/uno-row24-host-20261216; cmake --build build/uno-row24-host-20261216 --config Release --target blinker_uno_r4_task_cold_engine_tests blinker_uno_r4_task_storage_tests -- /m:1; ctest --test-dir build/uno-row24-host-20261216 -C Release -R "^blinker_uno_r4_task_(cold_engine|storage)_tests$" --output-on-failure.

RA4 target link NOT completed this increment. Existing docs/DEVICE_V2_R4_RESTRICTED_TASK_ADMISSION.md:52 specifies the maintained Core1.5.3 recipe; shared12.DeviceV2/.arduino-data/packages/arduino/hardware/renesas_uno currently contains only1.6.0. Matching supported build dependency/profile selection must be coordinated by main; do not patch dependency directories/public entry or bypass reviewed source pins. This host build is not a substitute for the complete RA4 candidate link, provisioning acceptance or physical restart/power recovery. Previous valid target/device receipts remain separate and are not overwritten.

Remaining main handoff: supply/confirm the matching reviewed RA4 recipe+dependencies for the current merged candidate, then one target build; separately assign physical acceptance if needed. Company/GitHub unchanged. Resource increment for main only: build/uno-row24-host-20261216 (rebuildable local host build cache, no device backup) and this repository test/doc update. No new worktree/tool/service.
