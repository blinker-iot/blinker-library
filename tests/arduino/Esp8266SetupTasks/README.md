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
5. 板端先关闭热点，最长用 25 秒试连。通过后才调用原库 `Blinker.enableTasks` 和 `Blinker.begin`，允许定时操作 `power`、`duty` 两个演示属性。指示灯常亮只表示本地启动且已连 Wi-Fi，快闪可能处于连接中或本次未完成。错误密码试连失败时没有写入该候选，排查后可重新按键开机。已有网络记录的板子在重启时直接复用原库记录，不进入开窗。
6. 另行核验设备上线、定时下发和执行、断网重启后的任务恢复。实物认证、手机路由、任务签名、持久化及业务验收均需单独测试。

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

## 本地验证

以下命令以设备库为工作目录。Arduino 脚本固定使用 `CompileOnly.h` 和无效服务器校验材料，入口禁用，不能烧录到设备。脚本不上传、不访问串口，并校验最终链接映射。库的公开架构清单尚未包含 ESP8266，编译会给出架构提示。

```text
python tests/arduino/Esp8266SetupTasks/compile.py --cli <arduino-cli> --config-file <arduino-cli.yaml> --build-path <独立构建目录>
```

在安装有 MSVC 的 x64 开发人员命令行中，指定 ESP8266 Core 3.1.2 源目录和已安装锁定依赖的 APP 工作树。Node.js 22 的 WebCrypto 执行实际发送适配，替换网络为本机标准输入输出，对端编译同一份 C++ 验证器和 Core BearSSL，完全离线。测试覆盖最大长度、空格保留、HTTP 头和长度、认证、逐字符篡改、错序、重放、超时及计时回绕。

```text
python tests/arduino/Esp8266SetupTasks/check_interop.py --core <Arduino-ESP8266-3.1.2> --app <blinker-app>
```

在 APP 工作树另运行 `node node_modules/vitest/vitest.mjs run src/app/tools/esp8266-provision/esp8266-setup.spec.ts`。
