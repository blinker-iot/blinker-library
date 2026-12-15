# ESP 系列签名 OTA

这是 DeviceV2 源码库里的可选应用固件接收器。当前正在运行的程序必须已接入接收器并主动开启维护窗口。之前未包含接收器的板，需要先走已授权的初装路径。手机应用的 Web 热更新与板端应用升级使用不同的密钥和文件。

## 接入

- 源码入口为 `src/BlinkerOTA.h`，不会随 `Blinker.h` 自动运行。适配 Arduino-ESP32 3.x 和 ESP8266 3.1.2。默认发行架构白名单未扩展，ESP8266 使用本地源码编译时有架构警告。
- 正常 WiFi Product 示例在 `tests/arduino/CompileWiFiProductOta/CompileWiFiProductOta.ino`。在本地草稿里替换设备与网络配置占位符。已有产品保留自己的配网、设备初始化、业务回调和 `Blinker.run()`，不要照搬示例凭据或再次初始化 Wi-Fi。没有 `LocalOtaPolicy.h` 时 OTA 关闭，原业务照常运行。
- 已保存网络的独立示例在 `tests/arduino/CompileSignedOta/CompileSignedOta.ino`。没有策略头时示例不调用联网或监听。默认由本地串口输入小写 u 调用 `armOtaWindow()`，打开单次窗口。
- 两个示例只在受控实验网络可显式定义 `BLINKER_OTA_ONCE_AT_CONNECT`，每次启动至多首次联网后尝试开窗一次。不要在公网暴露监听器。
- 接收器本身只要求流具备 `available()`、`connected()`、`read(uint8_t*,size_t)`，不扫描设备，不解析域名，不建立连接。没有原生 Wi-Fi 的型号需由调用方提供网络流。断网时由调用方立即 `cancel()` 并清退连接。每次轮询最多一次 1024 字节读，空闲 10 秒、总计 180 秒超时。底层擦写、验签仍会消耗同步执行时间。
- 仅在主循环使用一个接收器，禁止同时运行其他使用全局 Update 的操作。不要在中断、蓝牙回调或多个任务中直接调用。ESP8266 依赖核心的 BearSSL 第二栈和写入缓冲，堆空间不足时应拒绝进入维护。

## 加到现有 WiFi Product

在产品主程序中引用以下头文件，并按下一节生成本机策略。连接成功后，在主循环里响应本机按键或已鉴权的维护申请，每次申请仅调用一次 `requestMaintenance()`。授权判断由产品负责，禁止用普通属性写入直接触发。

```cpp
#include <BlinkerWiFi.h>
#include <BlinkerWiFiOTA.h>
#include "LocalOtaPolicy.h"

blinker::ota::WiFiWindow ota;

bool requestMaintenance() {
    return ota.arm(otaPolicy, millis());
}

// 保留原来的 setup() 和业务逻辑。
void loop() {
    Blinker.run();
    ota.poll(millis());
}
```

`arm` 在策略缺失、Wi-Fi 离线、监听失败、已有窗口、已暂存或提交失败时返回 false。等待连接最多 60 秒，重复申请不延长窗口。一旦接受连接，传输结束、超时、断网或产品主动调用 `ota.cancel()` 都会关闭窗口。用 `ota.active()` 判断是否仍开窗，`ota.state()` 保留最近一次传输状态。已暂存后先确认新版本和重启条件，不要再次投递。

窗口关闭时 `poll` 不查询 Wi-Fi，也不访问套接字。已连接但无数据时，轮询不等待下一包，不写 Flash。接收结果尽力回传，慢客户端或断线可能收不到回执。该行为只约束 OTA 增量，不改变产品本身的联网、重连或业务耗时。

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
- 新版回执分为 `STAGED`、`NOT_STAGED` 和 `OUTCOME_UNKNOWN`，均以换行符结束。仅在提交前确定失败时发送 `NOT_STAGED`，投递工具将其报告为 `REJECTED`。底层提交失败时，启动槽可能已经改变。接收器保留 `CommitFailed`、原序号和字节数，并拒绝本次实例再次接收。旧版回执 `REJECTED` 无法排除提交时失败，因此投递工具也按 `OUTCOME_UNKNOWN` 处理。保留原操作、序号和镜像摘要，先核实实际运行槽和启动槽，禁止通过新建实例、重启或再次投递来消除不确定状态。
- 清单复用网关 `firmware-trial-release.js`。前 54 字节依次为标记 8 字节、序号和长度各 4 字节大端、MAC 6 字节、SHA-256 32 字节，其后为 ECDSA P-256/SHA-256 的 DER 签名。网关已授权的 HTTP 路径可将成功响应的 X-Blinker-Firmware-Manifest 解码后和精确 Content-Length 一起传入 `start(policy, now, ByteView, contentLength)`，再轮询响应正文。账户授权、试点准入、令牌、启动证明沿用网关独立流程。此次不改变现有网关的 S3/C3 试点范围。
- 签名、序号、MAC、布局标记、容量、镜像芯片和 Flash 规格满足后才开始写应用区。最后一块校验通过后才交给 Update，随后才调用 end(false)。失败时暂存区域可能已经部分改写。不要把本地序号当作持久防回滚计数器。需要跨重启抑制重复尝试的产品，应将 sequenceFloor 设为已运行和已持久化尝试序号中的较大者。
- ESP32 检查非当前的 OTA 分区、启动分区一致性、未确认的镜像状态。未提供第二应用区的分区表不能直接升级。需由产品验证实际双分区布局与启动器回滚配置。ESP8266 使用当前草稿和文件系统之间的 Arduino 暂存空间，禁止在该区域自行保留业务数据。eboot 会在重启时复制应用，不提供双槽自动回滚。更新期间不要断电。
- Staged 之后由产品另行安排正常重启和运行版本、业务、健康及回滚验证。接收器不改凭据、配网、定时或存储配置，不主动重启。编译通过不代表实板升级成功。

## 回归

`node --test tests/host/test_signed_ota.cjs` 核对签名、目标和篡改拒绝。CMake 的 `blinker_signed_ota_tests` 覆盖关窗时零网络调用、静默连接、计时回绕、断网清退、分段、签名接入、截断、超时、锁冲突、错误写入以及最后一块校验，`blinker_firmware_trial_proof_tests` 保留现有试点证明回归。

本地验证时请在独立草稿生成测试公钥策略，使用测试设备配置并启用一次性实验触发，确保链接器保留 OTA 分支。可在 ELF 中检查 `DeviceKeyWifiProduct`、`SignedReceiver` 以及平台的 Update 入口。ESP8266 还要根据该板实际链接脚本的文件系统起点，减去当前完整草稿大小向上取整到 4096 字节后的占用，再核对候选固件的整扇区空间。完整草稿包括 eboot。ESP32 则应比较实际分区表和非运行槽大小，不可只看芯片型号。
