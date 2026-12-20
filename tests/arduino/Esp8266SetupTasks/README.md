# ESP8266 实验版首次配网和四个定时任务

仅适用于单独准入的 NodeMCU 实验板和启用了实验入口的 Android 点灯 APP。普通 ESP8266、原版 Blinker 和 ESP32 WiFiProv 均不直接兼容本示例。此目录独立于公开 QuickStart 和默认产品，既有 Wi-Fi 手填参数、存储、OTA 和设备授权流程保持原样。

## 使用前提

* 实验板采用 ESP8266 Core 3.1.2、4 MiB Flash，使用下述专用分区。先由维护人员核实实物容量、恢复材料、布局及介质准入。不要用历史 COM 号、编译参数或标称容量推断实板。
* 维护人员在独立的受保护环境提供产品配置。除实验开关和原库固定 Tasks4 策略外，必须有真实 HTTPS/MQTTS 配置、受信 CA、签名服务器 P-256 公钥环及已绑定的 DeviceKey。本流程只设首次联网参数，不分配云身份、不转移账号、不更换网络。
* 私有头文件 `Esp8266PrivateBoard.h` 放在工程以外的本地包含路径。它定义可清零的 `static BoardSetup board` 及 `static bool configured()`。后者只在工厂核实设备、密钥、证书、分区和任务介质后才返回真。字段见示例开头，绑定该板的 Wi-Fi STA MAC。每板分别生成独立的随机 WPA2 热点口令和 32 字节随机配网密钥。热点口令建议用至少 16 个随机字节的 Base64URL 文本。板卡标签提供热点名称、热点口令及 43 位 Base64URL 配网码，仅交付给持有者。DeviceKey 与两项配网材料不得互用，不能印在标签或输入手机。
* 原库使用普通 Flash。读取 Flash 有可能得到固件内的秘密和保存的 Wi-Fi 配置。不得将含真实配置的私有头、镜像、编译日志或设备备份提交到仓库。此方案不提供加密存储。
* 参考布局把原 4M2M 文件系统尾端缩短一个 8 KiB 块。两个任务扇区偏移分别为 `0x3f8000`、`0x3f9000`，EEPROM 位于 `0x3fb000`。不可在沿用旧文件系统的设备上直接套用。首次配网要求 EEPROM 扇区全空且已有正确初始化的空任务日志。发现未初始化、冲突、介质异常或未绑定的板卡会停止。示例只读检查，不自动格式化或初始化任务扇区。
* 手机需要 Android 原生测试配置启用 `BLINKER_ESP8266_LAB`，原生 HTTP 策略允许固定主机 `192.168.4.1`。本实验不放宽平台明文策略，浏览器、普通壳和未启用配置都不可发起操作。

## 操作与结果

1. 在指定实验板 GPIO4 接独立低有效按键。按住开机约 3 秒，指示灯慢闪后松开。仅在首次配置阶段提供 120 秒窗口，限一台手机。
2. 在手机的系统 Wi-Fi 设置连接板卡标签对应的 `BL8266-` 热点。确认保持此无互联网连接，返回工具页打开「ESP8266 实验配网」。
3. 输入独立配网码及目标 2.4 GHz WPA2 网络。SSID 限 1–32 字节，密码限 8–63 个可打印 ASCII 字符，保留首尾空格。
4. APP 显示收到配置仅表示板端认证并接受了内存候选。没有有效回执时先核对板端状态，不自动重发。切换页面会清除表单，已经发出的请求不能撤回。
5. 板端先关闭热点，最长用 25 秒试连。只有处于纯 STA 模式、获得单播地址并从 SDK 读回完全一致的网络名和口令时，才会保存首次联网信息。连接到旧网络、配置读取失败或口令不符时均放弃候选。成功后调用原库 `Blinker.enableTasks` 和 `Blinker.begin`，允许定时操作 `power`、`duty` 两个演示属性。指示灯常亮只表示本地启动且已连 Wi-Fi，快闪可能处于连接中或本次未完成。已有网络记录的板子在重启时直接复用原库记录，不进入开窗。
6. 另行核验设备上线、定时下发和执行、断网重启后的任务恢复。实物认证、手机路由、任务签名、持久化及业务验收均需单独测试。

首次试连结束会断开连接，正式程序还要重新入网。刚保存的网络在正式连接成功前保持待确认。设备重新入网和断电重启时，ESP8266 端口会在连接状态首次变为已连接时读回 SDK 当前配置，核对完整网络名、口令、纯 STA 模式及 IP，并再次检查连接状态。读回失败或不匹配时不写确认记录，正式连接仍受原有超时与重试策略约束。这个检查不能证明路由器身份或云端可用。

## 兼容性及消息约定

旧库 `11d54f91` 的 `src/Adapters/BlinkerMQTT.h` 使用 SmartConfig 或开放热点。当前 ESP32 WiFiProv 依赖原生 Security1 和专用授权流程。实验入口不调用这两套流程。Wi-Fi 数据复用 Android `prov-config` 的 `CmdSetConfig` 子集和原库 `validateInitialCloudWifiConfigWire`，外部传输仅限本实验。

原生 HTTP 客户端向 `http://192.168.4.1/blinker/esp8266/v1` 发送两个不可重试的 POST，请求体为 `application/jose`，禁止重定向。每条消息按 Compact JWE 的 `dir` 与 `A256GCM` 处理，固定保护头 `{"alg":"dir","enc":"A256GCM","typ":"blinker-esp8266-v1"}`，使用独立随机 96 位 IV 和 128 位认证标签。只有密文经过原生 HTTP 接口。每个阶段的首字节区分方向和用途。

| 阶段 | 认证后的载荷 |
| --- | --- |
| 1 | 0x01 和 16 字节手机随机数 |
| 2 | 0x02、同一手机随机数及 16 字节板端随机数 |
| 3 | 0x03、同一板端随机数及 CmdSetConfig |
| 4 | 0x04、同一手机随机数、同一板端随机数 |

发送端先验证阶段 2，板端只在当前时窗接受匹配阶段 3 一次。阶段错序、认证失败或超时使会话关闭。APP 不缓存凭据，不输出日志。可变字节缓冲区用后清零，JavaScript 字符串仍依赖运行时回收。

## 另选独立存储与签名 OTA 的实验布局

默认编译仍用 EEPROM 保存设备实例和网络。只有单独选择 `--atomic-ota` 才验证下列组合。不能在原 4M2M 文件系统或上述双扇区示例上直接覆盖升级，旧文件系统尾部可能仍有用户文件。先在独立维护流程中核实并备份原件、排除其他写入者、确认精确布局，并完成介质准入或迁移。本示例不分区、不格式化、不迁移，也不擦写旧 EEPROM。

| 物理范围（左闭右开） | 限定用途 |
| --- | --- |
| `0x000000–0x200000` | 运行镜像与 OTA 暂存，暂存的实时上限还受 Core 检查 |
| `0x200000–0x3f6000` | 专用文件系统，比标准 4M2M 末端少两个 8 KiB 块 |
| `0x3f6000–0x3f8000` | 设备实例、网络选择器和两份网络配置共用的双扇区快照 |
| `0x3f8000–0x3fa000` | Tasks4 双扇区日志 |
| `0x3fa000–0x400000` | 保留间隙、原 EEPROM 和 SDK 数据，均不分配 |

* 整个构建都要选同一布局并确认独占，见 `CompileOnlyAtomic.h` 和 `SetupAtomicLayout.h`。仅给草图定义开关会被拒绝。配置头另外实现 `exclusiveAtomicLayoutApproved()`，只有当前板、当前布局、四扇区独占及恢复材料均经核对才可放行。原 EEPROM 非空时，还须由 `legacyMigrationVerified(const blinker::DeviceInstanceId&)` 确认现有实例已经在独立维护流程完成迁移。缺证据就停止。示例不会在部分有效的快照上补造身份或网络。
* 首次设置只接受原 EEPROM 整扇区全空、两个日志均为首代空记录且其余字节全部擦净的状态。全空、曾清除过的日志、写入破损和不可读扇区均不能充当已准入的空日志。GPIO4 触发、关热点、纯 STA 试连后重新核验，再用原库编码器把新实例和首个网络一次写入同一快照并回读。完整记录重启时按常规加载。半写入的首次快照保留现场供维护核对。
* 在独立包含路径提供 `LocalOtaPolicy.h` 的 `otaPolicy`，使用专属产品及分区标记、可信签名者和已核实的序列下限。复用 `examples/EspWiFiOtaQuickStart/OtaButton.h`。产品正常启动、纯 STA 联网后，GPIO5 独立低有效按键先释放再按住 2 秒才开一次签名 OTA 窗口。出现热点、断网或地址变化会取消。不会自动重启或重试。编译用配置没有有效签名材料。

## 本地验证

以下命令以设备库为工作目录。Arduino 脚本固定使用 `CompileOnly.h` 和无效服务器校验材料，入口禁用，不能烧录到设备。脚本不上传、不访问串口，并校验最终链接映射。库的公开架构清单尚未包含 ESP8266，编译会给出架构提示。

```text
python tests/arduino/Esp8266SetupTasks/compile.py --cli <arduino-cli> --config-file <arduino-cli.yaml> --build-path <独立构建目录>
python tests/arduino/Esp8266SetupTasks/compile.py --cli <arduino-cli> --config-file <arduino-cli.yaml> --build-path <独立组合构建目录> --atomic-ota --objdump <xtensa-lx106-elf-objdump>
```

两条命令均可追加 `--pubsub-library <已安装的PubSubClient目录>`。默认编译也可加 `--objdump` 核对存储实现。脚本检查最终 ELF 中四任务轮询、快照读写、定时执行和 Flash 读写函数是否定义在可执行段内。原子版还检查独立存储、签名接收和 P-256 校验。指定 `--objdump` 时另查库实现和四个存储访问器，在构建目录生成 `layout-check.json`。其中容量按 4 KiB 对齐和预留窗口静态估算。链接检查不证明实板可用堆、签名授权、启动、掉电恢复或 OTA 验收。主机断电模拟见 `tests/internal/esp8266_atomic_bank/combined.cpp`。

已有构建可只读复核，无需重编或写入原目录。以下命令依次对应普通首配、原子首配和已配网接续版，仅核对 ELF 函数，完整构建另查布局与存储路由。

```text
python -I -B tests/arduino/Esp8266SetupTasks/compile.py --verify-elf <EEPROM版.ino.elf>
python -I -B tests/arduino/Esp8266SetupTasks/compile.py --verify-elf <原子首配版.ino.elf> --atomic-ota
python -I -B tests/arduino/Esp8266SetupTasks/compile.py --verify-elf <接续版.ino.elf> --atomic-ota --commissioned
python -I -B tests/arduino/ClassicEsp32DualOta/test_task_elf.py
```

在安装有 MSVC 的 x64 开发人员命令行中，指定 ESP8266 Core 3.1.2 源目录和已安装锁定依赖的 APP 工作树。Node.js 22 的 WebCrypto 执行实际发送适配，替换网络为本机标准输入输出，对端编译同一份 C++ 验证器和 Core BearSSL，完全离线。测试覆盖最大长度、空格保留、HTTP 头和长度、认证、逐字符篡改、错序、重放、超时及计时回绕。

```text
python tests/arduino/Esp8266SetupTasks/check_interop.py --core <Arduino-ESP8266-3.1.2> --app <blinker-app>
```

在 APP 工作树另运行 `node node_modules/vitest/vitest.mjs run src/app/tools/esp8266-provision/esp8266-setup.spec.ts`。

验证首次联网、正式连接与四任务恢复时，给上面的 Python 命令追加 `--window-core <Release/blinker_device_v2_core.lib>`。使用与本工作树匹配的 x64 MSVC Release 便携核心库。脚本从库目录或上一级的 CMakeCache.txt 读取资源配置及通道容量，保证测试程序和库的对象布局一致。没有配套 CMake 记录的独立库须使用 Arduino 默认资源配置。测试直接编入示例的 `prepare()`、原生窗口、站点适配和原子存储。Node 通过标准输入输出提供 APP 实际生成的两条密文。

成功首配后，`tests/internal/esp8266_atomic_bank/setup_tasks.h` 用首配生成的实例和合成授权写入四个 UTC 定时。在同一份模拟 Flash 上重建 `WifiConnectionLifecycle` 与 `Esp8266TaskModule<4>`，核验异常连接不误写确认记录、确认写入中断和回执丢失时保留任务。重启后先等授权和校时，首个到期任务执行一次。在下一次重启中重复同一时间段不再执行。另加 `--starter` 可单独验证无任务的首次联网镜像。

无线驱动、引脚、时间、分区位置和 NOR 介质由主机模拟，合成板卡资料只在临时测试环境使用。测试直接调用库内任务引擎，不走完整云端授权或消息投递，不连接实际路由器，也不启动 OTA。真实上电、Flash 断电、任务签名和设备上线需另行核验。
