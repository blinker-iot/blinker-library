# ESP32-S3 双路配网与持久定时试点

`esp32s3-dual-tasks4-v1` 使用同一个设备实例和四槽定时表。云端和管理员 BLE 都能通过已授权会话管理任务，支持整表 List 分页、typed grant 和设备结果证明。唯一允许定时的属性是软件布尔值 `power`，写入通过 `power.report(value)` 上报。`uptimeSeconds` 只提供运行时间。草稿不分配 GPIO。默认固件不安装 OTA 接收器，也不自动复位。

## 手机下拉菜单验收（默认关闭）

仅在本次测试需要下拉菜单时，给下方构建命令追加 `--display-mode`。普通构建保持八个字段。开启后，在原顺序末尾追加可读写枚举 `displayMode` 和只读文本 `displayLine`，能力指纹随之变化。请使用独立输出目录，并在手机上重新读取能力后再绑定控件。两个选项都沿用原分区、TLS、定时目标和启动确认规则。

1. 在指定的测试面板中，将“下拉菜单”绑定到 `displayMode`，将只读文字绑定到 `displayLine`。保留原布局，先记下开始时的选项和读数。
2. 首次启动默认为“概览”，例如 `100% / #3`。选“亮度”后只显示已有亮度，例如 `100%`。选“计数”后显示 `#3` 等当前计数，后续周期上报会递增。切换模式只控制软件摘要，无需操作开关或调节亮度，不覆盖自由文本 `statusText`。重启恢复“概览”。
3. 每次选择都分别核对设备命令回执、模式读回和摘要刷新。等待至少一次周期上报再重开面板，确认模式仍一致。回执未知时停在原操作核查，不重复发送。结束后恢复起始选项和原面板布局。

## 可选的签名 Wi-Fi 更新

在下面的命令中同时追加 `--ota-public <公钥路径> --ota-sequence <当前版本序号>`。可以与 `--display-mode` 同用。使用独立的 P-256 更新公钥，格式为仓库外的 91 字节 DER SPKI。不要复用任务签名公钥。序号为递增的十进制整数，从 1 开始。4294967294 是此配置的最后一个可用序号，后续无法继续递增。构建器只接受公钥，不签发、不上传。布局标记 `S3DT4P01` 要求 16 MiB Flash、3 MiB 应用槽及匹配的内嵌更新策略。

1. 仅此版本启用原生 USB CDC。USB 连接后可发送一整行 `S3 BOOT?` 查询启动分区、运行分区、下一槽和运行 ELF 摘要。摘要可与构建产物核对，和 BIN 的 SHA-256 分开使用。
2. 维护窗口默认为关闭。仅在当前板已获维护授权时，使用原生 USB CDC 发送一整行 `S3 OTA OPEN`。命令区分大小写，使用 LF 或 CRLF。仅在应用处于 Active、纯 STA 已联网、试运行已确认或无待确认升级、启动分区与运行分区相同且布局和描述符核对通过时才可能打开。首次 USB 安装无启动记录仅允许原 app0。AP 配网时不开窗。
3. `S3OTA/1 open` 表示端口 3233 等待一个客户端，等待连接最长 60 秒。发送端按[签名更新协议](../../../docs/ESP_SIGNED_OTA.md)校验板卡、布局和版本。`STAGED` 只代表写入并选中下一槽，需另行核实重启及健康确认。`OUTCOME_UNKNOWN` 时保留原请求和设备状态，先核对，禁止自动重试。开窗不会自动发起升级或复位。

如果首次升级失败后已回到初装的 app0，只有原 app0 记录完整、app1 确认为第二次选择且被标记为无效或已中止、两个分区记录及其校验值均符合预期时，才会报告 `check=recovered`。仍须通过本机重新请求维护，程序不会自动重发旧升级。

### 试运行看门狗（默认关闭）

仅在接受试运行失败时自动重启的签名版上追加 `--trial-watchdog`。收到 `STAGED` 后依然要另行安排首次重启。构建记录中的 `autoRestart=false` 表示暂存本身不重启，`trialWatchdog` 和 `restartOnVerifiedRollback` 单独记录试运行行为。

初次启动必须同时满足应用仍为 `PENDING_VERIFY`、运行槽与启动槽一致、布局和备用槽状态符合预期、IDF 确认备用应用可回退。此时在面板初始化前启动独立 FreeRTOS 任务。已有稳定应用、手动首刷、没有可核实的备用应用均沿用原来的主循环判定，不启动监督任务。

- 主循环明确判定失败或先到达 120 秒期限，走原有回退流程。只有回读当前槽已为 `INVALID` 且已选中原备用槽时才自动重启。监督任务创建失败按试运行失败处理。
- 如果初始化或主循环卡住，监督任务在期限到达后再次核对同一待确认应用及备用槽。通过时只请求重启，由已启用回退的引导程序处理未确认状态。监督任务不写启动记录。主循环已经接管确认或回退时，监督任务不得中断或重试该操作。
- 该任务依赖调度器、Flash 读取和系统重启路径仍然可用。无法覆盖进入 `setup()` 之前、内核停止调度、Flash 操作或关机回调本身卡死的情形。运行记录不确定时保留现场，不主动重启。

主机用例覆盖判断和抢占顺序。上板仍须单独验证受控阻塞后实际启动的槽、运行 ELF、原配置及业务恢复，并对照健康升级后跨越期限不会重启。

## 准备输入

原卡面板沿用软件测试程序的 `power`、`level`、`count`、`temperature`、`preciseValue`、`statusText` 和 `refresh`，在末尾追加 `uptimeSeconds`。亮度为百分比，状态文字最多 48 字节。启动时先填充本地属性，云端尚未连接时每 5 秒只更新演示温度，不增加上报计数。每次云端连接就绪即上报一组状态，此后每 5 秒更新。演示温度按设备运行时间变化，支持最短 5 秒的按需采样。添加采样能力后设备能力指纹会改变，应核对原有采样设置。只有 `power` 可以绑定定时任务。

在设备库根目录运行。需要 Python 3.12 和 `cryptography`（已用 44.0.0 做主机验证）、Git、Arduino CLI 1.3.1、Arduino-ESP32 3.3.11、PubSubClient 2.8、Windows Xtensa 2601 工具。CLI 的 YAML 旁应已有 `.arduino-data/packages/esp32/tools/esp-x32/2601/bin`。脚本不安装工具链。

**只使用已核对的外部公开配置与本次专用配网文件。** 两份 JSON 和全新的短输出目录都必须位于仓库外。用有访问控制的私有目录，输出路径不能含空白。不要把配网码、生成的头文件、编译日志、中间文件或固件加入 Git。固件本身包含可读的配网码。每个目标的配网码应单独管理。

| 参数 | 所需输入 |
| --- | --- |
| `--cli`、`--config` | 已核验的 Arduino CLI 可执行文件、相应的隔离 YAML |
| `--profile` | 用户明确选择的 D4 公开 JSON，沿用 [现有解析器](../../../tools/arduino_release_profile.py) 的 schema 1 |
| `--provisioning` | 只含字符串字段 `pop` 的 JSON。Security1 配网码只接受 16 至 64 字节可见 ASCII 字符，不能有空格，不使用旧构建探针的值 |
| `--output` | 原先不存在的新目录。失败后保留现场，下一次使用另一个新目录 |

公开 JSON 中 `channel` 为 `development`，`task_profile` 为 `esp32-cloud-task-d4-v1`，`firmware_version` 沿用所选配置。用 `control.host` 指定公司端点，`control.port` 固定为 443。`cloud_session_tls` 与 `mqtt_tls` 均为 true，`cloud_session_ca_pem` 与 `mqtt_ca_pem` 分别提供 PEM 证书。这些字段都在 `control` 下。脚本检查证书格式，部署方仍需核对端点和两条信任链的归属。

`server_keys.p256` 只接受一个 `id` 为 1 的 `public_key`，格式为 65 字节非压缩 SEC1 十六进制。DER SPKI 的 SHA-256 必须为 `02879e20a6ad6e021ed7e6c857f0a351db14b1568c467db519aac09920b6d061`。`server_keys.ed25519` 必须为空数组。构建器不生成或补入公钥，不接受账户、SSID、密码、DeviceKey、签名私钥或额外 JSON 字段。配网码应独立生成，不得由上述资料派生。

当前 S3 组合没有配置 NVS 加密验证器，因而要求外部配置已明确允许 `allow_plain_storage=true`。如果目标不允许明文存储，停止使用此试点。保护钩子阻止初始化失败时整区擦除 NVS，但不会提供加密，也无法保护外部工具进行的整片擦除。

## 构建与检查

```powershell
python -I -B tools/build_s3_dual_tasks.py --cli $cli --config $arduinoYaml --profile $publicD4Json --provisioning $externalPopJson --output $newPrivateDir
python -I -B tests/release/test_s3_dual_tasks.py -v
```

构建器只调用 `arduino-cli compile`，没有端口、上传或烧录模式。它使用 Git 已跟踪的当前库源码、独立草稿和 [原 S3 配方](../S3DualTasksOta/build.py)，复用 [分区表](../S3DualTasksOta/partitions.csv)、启动确认与 NVS 钩子。D4 仅提供端点、信任、公钥、版本与存储决策。库和草稿统一选择双路配置，禁止将两个单路宏拼接或混用 BLE-only rekey。

- 板型为 `esp32:esp32:esp32s3`，16 MiB Flash，QIO，硬件 CDC，关闭 PSRAM，`EraseFlash=none`。NVS 为 `0x9000` 起 20 KiB，otadata 为 `0xe000` 起 8 KiB。两个 3 MiB 应用槽分别从 `0x10000`、`0x400000` 开始。原 SPIFFS 和 coredump 位置不变。
- `inputs.json` 记录源码摘要、配置摘要、编译宏与板型。`target/S3DualTasksPilot.ino.bin` 是应用镜像。同名前缀的 `.elf`、`.partitions.bin`、`.bootloader.bin` 分别用于核对链接、分区和引导。不要将应用镜像与工具链生成的整片合并文件混用。
- 成功的 `verification.json` 包含应用、ELF、分区与引导摘要、扇区对齐余量、公开指纹和能力。核对 17 个库实现单元及 3 个草稿单元、启动确认调用、NVS、Cloud、typed BLE、List、双路配网符号与嵌入配置。默认构建拒绝签名接收器和维护更新窗口。显式选择签名版本时还要核对 USB CDC 的编译和链接、更新接收器、公钥、标记和序号。`otaWindow` 表示固件具备开窗能力，当前是否打开以现场回复为准。编译或验证失败时，不得仅凭存在 BIN 判断可用。
- 收据中 `hardwareAccess`、`hardwareVerified`、`writeAuthorized` 和 `runtimeSigningMatched` 均为 false。它只说明本地构建通过。编译没有连接网关验证在线签名者，也不授权写板。

## 运行边界

普通启动沿用 [Esp32WiFiBLEProduct](../../../src/BlinkerV2/arduino/platform/esp32/Esp32WiFiBLEProduct.h)。已有有效 DeviceKey 和 Wi-Fi 配置时直接恢复。需要初始配网时默认启用 BLE WiFiProv，经现有授权维护请求可切换至 SoftAP。两个承载共用原 10 分钟窗口和同一 Security1 配网码。不会同时开启两种承载，也不强制已有设备重新配网。

### 从手工 Wi-Fi 草图切换

手工草图通过 `ConfiguredDeviceKeySource` 使用编译时配置。新草图从 `bl_v2_access/root` 读取设备密钥和管理员记录。保留分区、网络和设备实例仍可能缺少这条记录。

- 若没有联合授权记录，需通过正常的 WiFiProv 首次接入流程，在服务端核对原卡归属，使用 Access Bootstrap 一同建立设备密钥和管理员凭据。只安装设备密钥不能获得管理员蓝牙权限。
- 若已有授权记录，先核对原卡、实例、管理员和密钥版本。旧记录可能属于更早的固件。遇到冲突、损坏或未知状态，保留原记录，不自动清空、覆盖或另建卡。
- 首次启用定时需要当前云会话和服务端授权。离线复用需要已经确认的授权记录，不能从设备广播或端口号推断。

只有处于待验证启动状态才运行 120 秒的试运行检查。连续健康观察要求云端、STA、管理员、定时表和可信时间都就绪，沿用原 5 秒健康门槛。全新或离线设备可能无法在此期间完成配网。没有有效旧槽时不能依赖自动回退。后续上板须另行核实目标身份、原分区、存储容量、安全状态、恢复原件和写入授权。射频切换、任务执行、断电后四槽恢复及手机实际读写需分别验证。
