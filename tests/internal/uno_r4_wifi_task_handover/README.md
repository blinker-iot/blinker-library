# UNO R4 配网与定时共用存储

本用例补充 [第 24 行冷启动回归](../../../docs/UNO-R4-ROW24-COLD-RECOVERY-20261216.md)。原有手工 WiFi 四槽构建和独立配网协议测试继续保留。这里让配网应用、实例、管理员记录、WiFi 配置和四槽定时使用同一份 `RenesasUnoPreferencesBlobBank`，并在重建所有对象后检查持久化状态。

## 身份缺失时如何处理

UNO WiFi 和 BLE 产品会沿用已有实例，兼容旧版编号为 6 的有效实例记录。首次启动只在已知存储槽全部为空时生成身份。若启动时返回 `StateConflict`，同时检测到实例已删除，或只剩网络、授权、任务及旧工厂记录，请保留原数据并核对该板的出厂或迁移记录。旧工厂流程可能只写入了已确认的 WiFi 配置，不能凭网络名认领设备。不要清空存储，也不要用另一块板的身份恢复。

## 主机验证

`main.cpp` 使用原库 `UnoWifiProvisioningApplication` 校验双向管理员证明。测试在已建立安全通道的边界输入固定测试摘要。管理员、授时、任务授权和时钟均使用测试数据。SDK Preferences 及传输异常由现有 Renesas 存根模拟。任务写入使用原库的四槽策略、持久化编解码和 `TaskEngine`。

- 启动测试按 WiFi 和 BLE 的初始化顺序调用真实的 `DeviceInstanceIdStore::loadOrCreate`，覆盖新板、清网和重置授权、旧版实例、仅有历史网络、记录损坏、断写和读超时。实例缺失时检查随机数调用次数及存储写入次数，生成期间出现新记录或超时也须停止写入。
- 首次配网和替换已确认的网络都从四条已持久化的 UTC 任务开始。排队回执不得写入。主循环提交后查询结果，重复序号不能重放。排队后轮换管理员凭据会拒绝旧请求。
- 配网从按键触发时起计 60 秒。用例模拟一秒后建立会话，在首次配网和换网的管理员读取期间跨过截止点，同时覆盖毫秒计数回绕。读取完成时已经到期则不提交网络，提前一毫秒则可提交。已经进入存储层的同步写入仍按原有日志规则结算。
- 分别在写入网络资料和切换生效网络时，注入已写但返回失败、读回失败、元数据读取失败、校验损坏和拒写。失败后不重复提交。比较全部非 WiFi 原始记录，确保实例、管理员和任务保持不变。
- 模拟断电后加载原选择器所指的网络，已切换时使用新网络。首次提交只有孤立资料或无效记录时，拒绝用 Sketch 默认配置覆盖。此时确认任务记录未丢，业务等待人工恢复。
- 有可用网络时检查四条任务、可信时间恢复前无回调、到期执行一次、任务写入不改变网络。第二次冷启动不得重复执行。

在仓库根目录使用本机 CMake 和 MSVC x64，无需外部依赖下载。

```powershell
$out = 'build/r24-join'
cmake -S tests/host -B "$out/core"
cmake --build "$out/core" --config Release --target blinker_device_v2_core
$lib = (Resolve-Path "$out/core/Release/blinker_device_v2_core.lib").Path
cmake -S tests/internal/uno_r4_wifi_task_handover -B "$out/host" "-DBLINKER_PORTABLE_CORE=$lib"
cmake --build "$out/host" --config Release --target uno_wifi_task_handover
ctest --test-dir "$out/host" -C Release -V
```

## ARM 链接检查

[UnoR4WifiTaskHandover](../arduino/UnoR4WifiTaskHandover/UnoR4WifiTaskHandover.ino) 与上述主机测试共用同一个 C++ 对象图。它只保留函数地址，`setup()` 和 `loop()` 不进入测试图。不要上传这个探针。使用本机已安装的 Arduino Renesas UNO 1.5.3、GCC 7-2017q4 和离线 CLI 配置，令 `$cliConfig` 指向独立配置文件，`$pubsub`、`$crypto` 指向本机已安装目录。

```powershell
$env:ARDUINO_UPDATER_ENABLE_NOTIFICATION='false'
$sketch = (Resolve-Path tests/internal/arduino/UnoR4WifiTaskHandover).Path
$flags = "-I$($sketch.Replace('\','/')) -DBLINKER_UNO_HANDOVER_LINK_ONLY=1"
arduino-cli compile --config-file $cliConfig --jobs 2 --fqbn arduino:renesas_uno:unor4wifi `
  --build-path "$out/arm" --library (Get-Location).Path --library $pubsub --library $crypto `
  --build-property "compiler.cpp.extra_flags=$flags" $sketch
arm-none-eabi-nm -S -C "$out/arm/UnoR4WifiTaskHandover.ino.elf" |
  Select-String 'uno_handover::compose|DeviceInstanceIdStore::loadOrCreate|UnoWifiProvisioningApplication::(handle|poll)|computeUnoWifiAdminProof|RenesasUnoPreferencesBlobBank::(verifyIdentityBootstrap|loadBounded|replaceBounded)|WifiCredentialStore::commit|TaskSnapshotStore::(load|replace)|TaskEngine::(begin|poll)'
```

标准 Core 只验证上述共用存储组件的 ARM 可链接性。该探针没有受保护 HCI 或 Secure Carrier 接口，也没有手机交互、网络认证、真实任务授权、无线连接或物理断电证据。没有改变受限构建、正式入口或准入条件。

空网络用例直接从未保存网络的存储开始。当前手工 WiFi 发布配置要求在 Sketch 中提供网络。两个内部扩展也会在干净存储上先写入 Sketch 的默认网络，随后按键进入换网流程。空网络用例无法证明在该产品入口能直接发起首次手机配网。
