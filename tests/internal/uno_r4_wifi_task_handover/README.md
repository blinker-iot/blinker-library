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
- 主控重启时，无线模块可能仍连着同名旧网络。WiFiS3 在首次状态和网络名查询连续失败时会返回 `WL_IDLE_STATUS` 和空名。此时与仍报告目标网络名一样，先断开并等待明确的断开状态，再使用新密码。全程沿用原连接时限。若一直无法确认断开，按原策略超时回退，不确认候选密码。
- 主机用例分别模拟明确断开、首次上电空名后确认断开、已知异名、同名旧连接以及查询持续失败。四条定时在换网后恢复，授时后触发一次，再次重启不重复执行。无线模块在实际首次上电时的断开响应仍需实板核对。

在仓库根目录使用本机 CMake 和 MSVC x64，无需外部依赖下载。

```powershell
$out = 'build/r24-join'
cmake -S tests/host -B "$out/core" -DBLINKER_HOST_RESOURCE_PROFILE=1
cmake --build "$out/core" --config Release --target blinker_device_v2_core
$lib = (Resolve-Path "$out/core/Release/blinker_device_v2_core.lib").Path
cmake -S tests/internal/uno_r4_wifi_task_handover -B "$out/host" "-DBLINKER_PORTABLE_CORE=$lib" -DBLINKER_UNO_PRODUCT_TESTS=ON
cmake --build "$out/host" --config Release
ctest --test-dir "$out/host" -C Release -V
```

启用 `BLINKER_UNO_PRODUCT_TESTS` 时，`button_tasks.cpp` 还在同一 UNO 产品中组合按键首配和四槽定时。先写入与本地测试实例及设备密钥匹配的四条 UTC 任务，走管理员验证和网络提交，再分别模拟提交后尚未连接即重启、正常确认和确认时拒写、损坏或写入成功却返回失败等情况。每次冷启动都重建产品，验证原网络和任务能恢复。通过 `TimeSyncService` 注入测试应答，授时前不执行，第一条到期只触发一次，第二次重启回到相同时刻也不重复执行。若回调后结果写入失败，保留 `Claimed` 表示结果未知，不能当作执行完成。最后读回四条记录检查其进度和时间。

这条组合用例仅运行在主机，使用现有构建契约的测试实现与模拟的无线、存储及授时输入，不覆盖受保护固件的链接、服务器授权、真实网络或物理掉电。下方 ARM 探针仍只覆盖共用存储组件。

同一次开机也会连续开启多个按键配网窗口。设备保留上一个窗口的注册与配网结果，直到接受新的按键请求。过期请求不会抹掉旧结果。新窗口打开时，两项结果都从未完成开始。主机在 Secure Carrier 路径验证首次成功、再次打开后取消、第三次提交相同网络。取消后恢复原连接，重复提交无需写入存储。接着模拟两次冷启动，核对四条任务和到期回调，避免重复执行。受保护 HCI 路径仍需配套板包单独验证。

### 同一次启动中配网、授时和执行定时

上述 CTest 还会直接运行 `UnoR4ButtonTasksQuickStart`。完成按键配网后继续调用示例的 `loop()`，让原库发出设备会话 HTTP 请求、订阅 MQTT、协商 BBP/2 功能并主动请求时间。测试只在 WiFiClient 和 PubSubClient 边界用内存收发，按请求关联号、时钟随机数和协议格式应答。不会连接服务器，也不直接给引擎设置时间。

| 主机用例后缀 | 核对内容 |
| --- | --- |
| `clock` | 已有四条 UTC 任务，第一条到期前一毫秒仍为关，到期时示例回调将虚拟 `power` 上报为开。 |
| `holdover` | 成功授时后立即断网，保持离线一分钟，到期时照常执行。 |
| `late` | 首次响应超过允许往返时间一毫秒，保留未同步状态。等待原重试间隔后，下一条请求得到有效应答。 |
| `reconnect` | 目录读取准备期间断线，五秒后使用已保存网络重连，在上次挑战的原有效期内能为新请求返回对应挑战。 |
| `no_time` | 已订阅且云会话可用，但对端未协商授时。即使能收到目录读取挑战，等待 61 秒后仍不会执行 UTC 任务或改写存储。 |

已执行的场景会核对任务日志的两个槽均有变更，其他网络、管理员和实例记录逐字节保持不变。目录检查只验证准备请求和挑战，未签发授权、提交读取或更改任务。设备会话回应来自本机夹具，未验证公司服务端对凭据的接受、实板配网和物理授时。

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

## 内部按键首配

[UnoR4ButtonTasksQuickStart](../arduino/UnoR4ButtonTasksQuickStart/README.md) 在同一个 Sketch 中使用按键配网和持久定时。启用上面的 `BLINKER_UNO_PRODUCT_TESTS` 后，主机测试直接运行它的 `setup()` 与 `loop()`。空密钥与 RPC 故障应在进入配网前停止。正常路径在独立构建目录使用固定测试身份，先放入四条定时，再执行按键、管理员证明与入网确认，最后比较原有的持久记录。测试身份只供主机使用。

手工 WiFi 发布配置仍要求 Sketch 提供网络。内部受保护的 UNO R4 WiFi 产品若需要首次从手机接收网络，须在构建中显式启用 `BLINKER_INTERNAL_R4_UNO_BUTTON_FIRST=1`，指定确实已接线的空闲按键 `BLINKER_UNO_WIFI_SETUP_BUTTON_PIN`，并且仅使用一种匹配的内部扩展。可用的扩展为带受保护 HCI 的 `BLINKER_INTERNAL_R4_UNO_WIFI_ADMIN=1` 或带配套桥程序和 Core API v1 的 `BLINKER_INTERNAL_R4_UNO_SECURE_CARRIER=1`。这些宏不能替代所需的 Core、签名配置、传输组件或产品准入。

在此构建里用 `Blinker.begin(deviceKey, "", "", power)` 明确省略预置网络，沿用原设备密钥与业务属性。有效的已选网络仍优先加载。提供非空 SSID 时沿用原有的 Sketch 回退逻辑。只有确认三个网络记录都为空时才会在无网络状态下等待按键。网络记录孤立、损坏或读取失败时不得覆盖。上电时已按住的按钮不会触发窗口，需先松开再长按三秒。

没有管理员记录时，需先由匹配服务签发注册授权，板端用对应签名公钥核验，授权安装完成后才能在同一按键窗口继续配网。已有管理员时也要由匹配原设备身份、授权代次及凭据版本的全权限控制器在安全通道内完成 UNO 双向证明。未保存网络时请求 `EmptyNetwork`，已有网络时请求 `ReplaceNetwork`。配网提交回执只证明存储写入，退出设置后才恢复站点连接。

上面的产品测试需要默认容量的 Small 核心，普通主机套件默认编译 Standard，两种对象布局不可混用。测试通过真实 `Blinker.begin` 检查入口，用 UNO 产品生命周期及 Secure Carrier 执行首配和冷启动。按键、Preferences、WiFiS3 与安全传输桥由主机模拟。空白实例只验证进入注册阶段。另一次启动注入测试管理员后验证双方证明、网络提交、停止和重连。未在板上执行签名注册、实际 HCI 传输、手机操作或物理断电。共用存储用例另行验证四条定时和管理员记录在等待首配与换网时保持不变。既有手工四槽发布配置不变。
