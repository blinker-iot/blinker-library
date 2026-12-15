# ESP 系列签名 OTA

这是 DeviceV2 源码库里的可选应用固件接收器。原程序包含 `BlinkerOTA.h` 并主动开启维护窗口后才能使用。之前未包含接收器的板，需要先走已授权的初装路径。手机应用的 Web 热更新与板端应用升级使用不同的密钥和文件。

## 接入

- 源码入口为 `src/BlinkerOTA.h`，不会随 `Blinker.h` 自动运行。适配 Arduino-ESP32 3.x 和 ESP8266 3.1.2。默认发行架构白名单未扩展，ESP8266 使用本地源码编译时有架构警告。
- 可运行的独立示例在 `tests/arduino/CompileSignedOta/CompileSignedOta.ino`。没有本机的 `LocalOtaPolicy.h` 时不联网、不监听。使用已经配网的产品时，保留现有 Wi-Fi 和 `Blinker.run()`，只接入接收器、监听器、`pollOta()` 和应用自己的维护授权。不要再次初始化 Wi-Fi。
- 默认在有已保存网络的独立例程中，由本地串口输入小写 u 打开单次窗口。无需串口时，可从主循环收到本地按键或已鉴权维护指令后调用 `armOtaWindow()`。受控实验网络可显式定义 `BLINKER_OTA_ONCE_AT_CONNECT`，每次启动只在首次联网时开启一次。一个窗口只接受一次连接，空闲 60 秒即关闭。不要在公网暴露监听器。
- 接收器本身只要求流具备 `available()`、`connected()`、`read(uint8_t*,size_t)`，不扫描设备，不解析域名，不建立连接。没有原生 Wi-Fi 的型号需由调用方提供网络流。断网时由调用方立即 `cancel()` 并清退连接。每次轮询最多一次 1024 字节读，空闲 10 秒、总计 180 秒超时。底层擦写、验签仍会消耗同步执行时间。
- 仅在主循环使用一个接收器，禁止同时运行其他使用全局 Update 的操作。不要在中断、蓝牙回调或多个任务中直接调用。ESP8266 依赖核心的 BearSSL 第二栈和写入缓冲，堆空间不足时应拒绝进入维护。

## 离线准备与投递

工具为 Node.js 22 的 `tools/signed-ota.cjs`。准备本人有权使用的离线 P-256 签名私钥和对应的 DER 格式公钥（SPKI，未压缩点，91 字节）。私钥只在签名端使用，不进入仓库、接收器或分发目录。每个产品、芯片和分区布局使用独立的 8 位大写字母数字标记。示例标记和 MAC 仅用于说明。

1. 构建当前程序时生成策略头，例如当前序号为 12。使用独立的本机草稿目录，头文件放在草稿旁。新版本重新生成头文件并使用新序号 13。已存在的输出不会被覆盖。

```text
node tools/signed-ota.cjs policy --public signer.spki.der --marker LAB32S31 --sequence 12 --out LocalOtaPolicy.h
```

2. 用原板型、实际 Flash 容量和相同的分区布局编译新版本。ESP32 使用普通应用 .bin。ESP8266 使用包含 eboot 的未压缩草稿 .bin。不要使用合并整片、引导程序、分区表、文件系统或备份。核对新固件自身的序号和维护入口。序号上限为 4294967295，每次严格增加。签名端须独立确认应用文件与目标产品对应。

3. 将签名绑定到真实目标板。ESP32 读取出厂 eFuse 基础 MAC，ESP8266 读取 STA MAC。命令中 MAC 为 12 位小写十六进制，不带分隔符。check 仅读取并验证独立公钥、目标、序号、签名和镜像。

```text
node tools/signed-ota.cjs sign --public signer.spki.der --key release.pem --chip esp32s3 --marker LAB32S31 --sequence 13 --mac 020102030405 --image app.bin --dir release13
node tools/signed-ota.cjs check --public signer.spki.der --chip esp32s3 --marker LAB32S31 --sequence 13 --mac 020102030405 --dir release13
```

4. 真正投递前先确认设备、授权、窗口、分区、恢复方案和升级包哈希。只在已授权的局域网使用 send。主机必须明确指定单个私网 IPv4。参数沿用 check，再加 `--host` 和经核对的 `--sha256`。没有自动发现、重试或自动复位。工具返回的 STAGED 是应用待启动回执。连接在发送后丢失一律按 OUTCOME_UNKNOWN 处理，先核原状态，禁止自动重发。

## 边界和恢复

- 局域网示例使用 TCP 3233，先发送 1 字节清单长度，再发清单和定长镜像。签名提供来源与完整性验证，不加密局域网内容，传输回执也不提供设备身份认证。仅限受控网络，避免将秘密嵌入固件。
- 清单复用网关 `firmware-trial-release.js`。前 54 字节依次为标记 8 字节、序号和长度各 4 字节大端、MAC 6 字节、SHA-256 32 字节，其后为 ECDSA P-256/SHA-256 的 DER 签名。网关已授权的 HTTP 路径可将成功响应的 X-Blinker-Firmware-Manifest 解码后和精确 Content-Length 一起传入 `start(policy, now, ByteView, contentLength)`，再轮询响应正文。账户授权、试点准入、令牌、启动证明沿用网关独立流程。此次不改变现有网关的 S3/C3 试点范围。
- 签名、序号、MAC、布局标记、容量、镜像芯片和 Flash 规格满足后才开始写应用区。最后一块校验通过后才交给 Update，随后才调用 end(false)。失败时暂存区域可能已经部分改写。不要把本地序号当作持久防回滚计数器。需要跨重启抑制重复尝试的产品，应将 sequenceFloor 设为已运行和已持久化尝试序号中的较大者。
- ESP32 检查非当前的 OTA 分区、启动分区一致性、未确认的镜像状态。未提供第二应用区的分区表不能直接升级。需由产品验证实际双分区布局与启动器回滚配置。ESP8266 使用当前草稿和文件系统之间的 Arduino 暂存空间，禁止在该区域自行保留业务数据。eboot 会在重启时复制应用，不提供双槽自动回滚。更新期间不要断电。
- Staged 之后由产品另行安排正常重启和运行版本、业务、健康及回滚验证。接收器不改凭据、配网、定时或存储配置，不主动重启。编译通过不代表实板升级成功。

## 回归

`node --test tests/host/test_signed_ota.cjs` 核对签名、目标和篡改拒绝。CMake 的 `blinker_signed_ota_tests` 覆盖分段、签名接入、截断、超时、锁冲突、错误写入以及最后一块校验，`blinker_firmware_trial_proof_tests` 保留现有试点证明回归。真实构建应提供本地测试公钥，使示例的 OTA 分支实际参与编译。
