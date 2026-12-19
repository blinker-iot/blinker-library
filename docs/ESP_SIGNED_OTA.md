# ESP 系列签名 OTA

这是 DeviceV2 源码库里的可选应用固件接收器。当前正在运行的程序必须已接入接收器并主动开启维护窗口。之前未包含接收器的板，需要先走已授权的初装路径。手机应用的 Web 热更新与板端应用升级使用不同的密钥和文件。

## 接入

### 可从 Arduino IDE 打开的示例

使用 [EspWiFiOtaQuickStart](../examples/EspWiFiOtaQuickStart/README.md)。先在库目录外另存草稿，填入自己副本中 `UserConfig.h` 的三项配置。保留占位符时不启动产品。填好配置但没有本地策略时，只运行普通 WiFi 产品。原有示例的行为不变。

启用签名更新时，按所用板卡的原理图选择一个空闲、支持内部上拉的输入脚，避开启动、Flash 和总线引脚。在副本中设置 `WIFI_OTA_BUTTON_PIN`，接入对地常开按钮。按下方步骤生成当前版本的 `LocalOtaPolicy.h`，放在草稿旁。没有选脚时，带策略的示例将拒绝编译。不得将配置过的草稿或策略头放回发行库。

WiFi 已连接时，先松开按钮，再按住两秒以申请一次窗口。已开窗期间、上电就按住、断线时持续按住或 WiFi 自动重连均不会重复申请。开窗后 60 秒内只接受一次连接。结果不明或已暂存时不要重复投递。该示例不主动重启，不开启实验自动窗口，也不改变默认架构或云端试点范围。

### 其他集成入口

`BlinkerWiFiOTA.h` 的维护窗口只在纯 STA 模式、已联网且拿到有效 IPv4 地址时打开。监听器绑定本次 STA 地址。配网热点仍开着、地址尚未分配或端口绑定失败时，`arm()` 返回 false。后续 `poll()` 发现断网、切到 AP+STA 或地址改变会结束当前窗口并取消未提交的传输。网络恢复后须重新授权开窗。固件签名和设备身份检查继续生效。

- 源码入口为 `src/BlinkerOTA.h`，不会随 `Blinker.h` 自动运行。适配 Arduino-ESP32 3.x 和 ESP8266 3.1.2。默认发行架构白名单未扩展，ESP8266 使用本地源码编译时有架构警告。
- 正常 WiFi Product 示例在 `tests/arduino/CompileWiFiProductOta/CompileWiFiProductOta.ino`。在本地草稿里替换设备与网络配置占位符。已有产品保留自己的配网、设备初始化、业务回调和 `Blinker.run()`，不要照搬示例凭据或再次初始化 Wi-Fi。没有 `LocalOtaPolicy.h` 时 OTA 关闭，原业务照常运行。
- 已保存网络的独立示例在 `tests/arduino/CompileSignedOta/CompileSignedOta.ino`。没有策略头时示例不调用联网或监听。默认由本地串口输入小写 u 调用 `armOtaWindow()`，打开单次窗口。
- 上面两个 `tests/arduino` 编译样例只在受控实验网络可显式设置 `BLINKER_OTA_ONCE_AT_CONNECT=1`，每次启动至多首次联网后尝试开窗一次。未设置或设为 0 时不自动开窗。不要在公网暴露监听器。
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

2. 用原板型、实际 Flash 容量和相同的分区布局编译新版本。ESP32 使用普通应用 .bin。签名和复核时会检查应用描述头、各段长度、末尾对齐填充、异或校验，以及镜像头声明的 SHA-256。无内嵌摘要的镜像仅有格式和异或校验，无法发现所有签名前的损坏。尾部附带额外签名块的定制镜像不在此工具支持范围。ESP8266 使用 Core 3.1.2 默认 elf2bin 输出的未压缩草稿 .bin，要求 eboot 两节和应用五节、完整长度、校验值与 CRC。签名工具拒绝截断或尾部追加。不要使用合并整片、引导程序、分区表、文件系统或备份。核对新固件自身的序号和维护入口。序号上限为 4294967295，每次严格增加。签名端须独立确认应用文件与目标产品对应。

3. 将签名绑定到真实目标板。ESP32 读取出厂 eFuse 基础 MAC，ESP8266 读取 STA MAC。命令中 MAC 为 12 位小写十六进制，不带分隔符。check 仅读取并验证独立公钥、目标、序号、签名和镜像。

```text
node tools/signed-ota.cjs sign --require-policy --public signer.spki.der --key release.pem --chip esp32s3 --marker LAB32S31 --sequence 13 --mac 020102030405 --image app.bin --dir release13
node tools/signed-ota.cjs check --require-policy --public signer.spki.der --chip esp32s3 --marker LAB32S31 --sequence 13 --mac 020102030405 --dir release13
```

使用本库生成的 `LocalOtaPolicy.h` 时，签发、复核和投递都带 `--require-policy`。工具按 ESP 的 `Policy` 内存布局核对应用内唯一的标记、序号和 P-256 公钥。识别出冲突或多份策略时始终拒绝。若链接优化丢弃了策略，带此参数的命令也会拒绝，需要检查最终产物。通用流接收器仍可处理不嵌入此结构的独立产品。

这项检查用于防止误签旧包，不能证明设备运行时使用了该结构。跨重启的防重放还需要设备端保留已接受的最高序号。

4. 真正投递前先确认设备、授权、窗口、分区、恢复方案和升级包哈希。只在已授权的局域网使用 send。主机必须明确指定单个私网 IPv4。参数沿用 check，再加 `--host` 和经核对的 `--sha256`。没有自动发现、重试或自动复位。工具返回的 STAGED 是应用待启动回执。连接在发送后丢失一律按 OUTCOME_UNKNOWN 处理，先核原状态，禁止自动重发。

### 投递前核对

- `check` 只校验本地文件，无法读取设备的运行序号。即使首次安装包签名正确，也不能把它重新投给同一序号的应用。准备下一版时，要让新程序内的策略与新清单序号一致，并且严格高于当前运行序号和适用的已保留尝试序号。
- `WiFiWindow` 接收局域网连接。发送工具须能直接访问设备的私网 IPv4 和 TCP 3233。先通过现有设备状态核实目标和地址。不要用端口探测确认窗口，第一条连接就会占用它。工具在建立连接前失败时返回 `NOT_SENT`。
- 网关试点由设备主动申请授权并下载。只接入 `WiFiWindow` 的应用不会主动向网关请求镜像或上报启动证明。两种入口复用发布文件，HTTP 响应中的清单放在头字段中，正文不加局域网的清单长度字节。

## 边界和恢复

- 局域网示例使用 TCP 3233，先发送 1 字节清单长度，再发清单和定长镜像。签名提供来源与完整性验证，不加密局域网内容，传输回执也不提供设备身份认证。仅限受控网络，避免将秘密嵌入固件。
- 新版回执分为 `STAGED`、`NOT_STAGED` 和 `OUTCOME_UNKNOWN`，均以换行符结束。仅在提交前确定失败时发送 `NOT_STAGED`，投递工具将其报告为 `REJECTED`。底层提交失败时，启动槽可能已经改变。接收器保留 `CommitFailed`、原序号和字节数，并拒绝本次实例再次接收。旧版回执 `REJECTED` 无法排除提交时失败，因此投递工具也按 `OUTCOME_UNKNOWN` 处理。保留原操作、序号和镜像摘要，先核实实际运行槽和启动槽，禁止通过新建实例、重启或再次投递来消除不确定状态。
- 清单复用网关 `firmware-trial-release.js`。前 54 字节依次为标记 8 字节、序号和长度各 4 字节大端、MAC 6 字节、SHA-256 32 字节，其后为 ECDSA P-256/SHA-256 的 DER 签名。网关已授权的 HTTP 路径可将成功响应的 X-Blinker-Firmware-Manifest 解码后和精确 Content-Length 一起传入 `start(policy, now, ByteView, contentLength)`，再轮询响应正文。账户授权、试点准入、令牌、启动证明沿用网关独立流程。此次不改变现有网关的 S3/C3 试点范围。
- 签名、序号、MAC、布局标记、容量、镜像芯片和 Flash 规格满足后才开始写应用区。最后一块校验通过后才交给 Update，随后才调用 end(false)。失败时暂存区域可能已经部分改写。不要把本地序号当作持久防回滚计数器。需要跨重启抑制重复尝试的产品，应将 sequenceFloor 设为已运行和已持久化尝试序号中的较大者。
- ESP32 按下一 OTA 槽的实际长度检查镜像。启动分区与运行分区的类型、子类型、起点和长度必须一致。运行分区、下一 OTA 槽和 otadata 必须按各自擦除扇区对齐、位于芯片报告的 Flash 容量内且互不重叠。两个应用分区的子类型须不同，otadata 至少有两个扇区。只有单个工厂分区时无法进行应用 OTA。
- 只接受 VALID 或 UNDEFINED 的运行状态。工厂镜像或无记录的首次 OTA_0 仅在两个选择记录均可读且全为 FF 时放行。未确认、无效、中止或其他查询错误均拒绝。Arduino-ESP32 3.3.11 默认 `verifyOta()` 会返回 true，可能在应用 `setup()` 前确认新镜像。产品需独立配置启动确认和业务健康检查，不能假设业务失败会自动回滚。
- ESP32 在 `Update.end(false)` 成功后还会回读启动分区，核对写入前选定的应用槽类型、子类型、地址和大小。启用引导程序回滚时，目标镜像记录必须为 `NEW`，未启用时必须为 `UNDEFINED`。核对不通过或查不到记录时返回 `OUTCOME_UNKNOWN`。进入提交阶段后，同一次启动内更换接收器也无法重新写入。提交前断网则取消传输，恢复网络后需要重新授权。收到 `STAGED` 仍须在正常重启后核对运行版本和业务状态。
- ESP8266 按当前草稿与文件系统之间的 Arduino 暂存空间计算，核对物理容量、配置容量及草稿大小，读取失败时拒绝写入。禁止在此区域保留业务数据。接收器在提交前按 Core 3.1.2 的原始镜像格式检查第二段应用头、完整长度和内嵌 CRC。校验失败可能已写入部分暂存区。eboot 会在重启时复制应用，不提供双槽自动回滚。更新期间不要断电。
- Staged 之后由产品另行安排正常重启和运行版本、业务、健康及回滚验证。接收器不改凭据、配网、定时或存储配置，不主动重启。编译通过不代表实板升级成功。

## ESP32 跨重启保留尝试序号

需要防止回退到旧镜像后重放同一发布包的产品，须在两个槽的固件中都选用持久接收器。普通 `Receiver` 和 `WiFiWindow` 仍然只检查传入的 `sequenceFloor`。产品不得另留未保护的更新入口。首次从不支持该策略的固件迁移时，要把旧槽仍可接受旧包列入迁移风险。

1. 在产品草稿目录单独建立 `NvsPreservation.cpp`，只写 `#include <BlinkerEsp32OtaNvsPreservation.h>`。在原链接选项中追加 `-Wl,--wrap=esp_partition_erase_range`，保留其它链接保护。已有同名防擦实现的工程只保留一份，检查整个 ELF 的实际调用关系。Arduino-ESP32 3.3.11 在 `setup()` 前发现 NVS 空间或版本异常时可能整区擦除。该包装拒绝整区擦 NVS，保留正常分区操作。它不防物理刷写或还原旧快照。
2. 受控出厂工序中，先根据已核验的 eFuse MAC、8 字节布局标记、签名公钥和可信的当前序号生成基线。可用 `blinker::ota::encodeSequenceRecord(policy, mac, record)`，其中 `mac` 是 `uint8_t[6]`，`record` 是 `blinker::ota::SequenceRecord`。此函数只生成字节。工序负责在默认 NVS 的 `bl_v2_ota` 名称空间、`attempt` 键预置并核对 `record.bytes`。禁止每次开机写基线或按旧固件序号重建丢失的记录。换布局、公钥、设备或恢复备份时必须另行核实历史最高尝试序号。
3. 记录为 40 字节。前 8 字节是 ASCII `BOS1` 和大端 32 位非零尝试序号。后 32 字节为 SHA-256，输入按顺序拼接前 8 字节、6 字节 MAC、8 字节标记、91 字节 P-256 公钥 SPKI。该摘要检测误配和损坏，不提供对抗恶意存储改写的保护。
4. 引用 `<BlinkerEsp32OtaSequence.h>`。网关正文使用 `blinker::ota::PersistentReceiver`，局域网使用 `blinker::ota::PersistentWiFiWindow`，调用方式同上述接收器。启动可用 `inspectSequence(policy, stored)` 单独只读检查，`stored` 是 `uint32_t`。仅当返回真时使用该值。可读不代表允许开窗，须另行核对首启健康、授权和窗口。示例见 [独立链接测试](../tests/arduino/CompileEsp32OtaSequence/CompileEsp32OtaSequence.ino)，其中测试公钥不可用于签发。

开窗、开始接收和写镜像前只读核对。记录缺失、长度异常、全空、绑定不符、读取失败、记录低于本固件序号或已达 `UINT32_MAX` 都会拒绝。新序号须严格高于记录。签名、完整摘要和镜像写入均通过后，先复核记录，再更新 NVS、提交、关闭、重新只读核实，最后才调用 `Update.end(false)`。同一时间须由一个任务独占 OTA 和该记录。

若保存前断电，旧槽仍被选中，旧记录可能仍在，不能据此认定投递成功。若记录已持久而应用未激活、启动失败或回退，仍会拒绝再次使用相同序号。若存储结果无法确认，接收器返回 `CommitFailed` 并停止应用提交。开始保存后，本次启动内所有持久接收器都拒绝再接收。后续 `inspectSequence` 只供诊断，不消除未知结果。接收前发现记录不可用时，`start` 返回假且状态为 `SequenceUnavailable`。不可自动擦库、换用普通接收器或自动重发。

## ESP32 由业务决定首次启动结果

Arduino-ESP32 3.3.11 的默认 `verifyOta()` 会在 `setup()` 之前返回成功。需由业务验收时，在待升级的应用构建时就要选择延后确认。仅在旧应用里改接收端，或只在新应用的 `setup()` 中检查状态，都来不及改变该次启动的默认行为。此选项不会随接收器、普通示例或库安装而启用。

在新应用的私有草稿里创建一个独立的 `BootPolicy.cpp`，仅此一个编译单元写入以下两行。不要放进静态库或中断回调，也不要与其他产品的启动确认钩子叠加。

```cpp
#define BLINKER_ESP32_OTA_BOOT_IMPLEMENTATION 1
#include <BlinkerEsp32OtaBoot.h>
```

在主程序里只包含 `<BlinkerEsp32OtaBoot.h>`。开始处理业务前调用一次 `blinker::ota::inspectBoot()`，在内存中保留本次 `BootReview`。实际检查可能包含读取备用镜像，请勿在循环中反复轮询。整个决策过程由主程序中的单个所有者执行，不与更新写入、切槽、睡眠或其他分区操作并行。

1. 仅 `BootPhase::PendingVerification` 允许决策。启动钩子未执行、分区或 OTA 记录不可用、运行槽和启动槽不一致、状态读取失败或不处于首次待确认状态时均拒绝操作。常规启动或初装时通常不需要任何决定。不能把 `NotPending` 或查不到记录当成新版本已通过业务验收。
   初装的运行槽即使没有镜像记录，只要启动选择已切到另一槽，检查也会给出 `DifferentBootSlot`，限时试运行返回 `Refused`。此时保留原投递结果，先核实启动选择。
2. 由产品核对预期版本、凭据及存储可读性、必要外设、关键业务，以及产品自己的检查期限。仅全部满足后显式调用 `blinker::ota::confirmHealthyBoot(review)`。只有写入成功且回读同一槽已为 `VALID` 才返回 `BootDecision::HealthConfirmed`。
3. 业务明确失败且 `review.rollbackPossible` 为真时，可显式调用 `blinker::ota::selectRollback(review)`。仅在再次检查备用应用可用、平台选择回退成功、回读当前槽为 `INVALID` 且启动已指向另一应用槽时返回 `BootDecision::RollbackSelected`。该调用不重启。按产品维护安排重启后再核对实际运行槽、版本和业务状态。
4. `Refused` 代表本次决策未写入。没有可用回退镜像时要保留失败现场并安排人工恢复，不能为了消除提示确认健康。`OutcomeUnknown` 或 `AlreadyAttempted` 时保留原操作和槽位信息，不重放或改选相反结果。业务判断未完成时不要自动批准，已启用回滚的引导程序可能在下一次复位时放弃待确认镜像。

该入口仅对已核的 Arduino-ESP32 3.3.11 开放，要求应用和引导程序的回滚编译开关都开启。编译开关无法证明板上实际安装的引导程序支持回滚。上板前应核对原引导程序、双 OTA 槽和元数据分区，确认存在可恢复的旧应用。ESP8266 的 eboot 复制流程不适用。

`tests/arduino/CompileEsp32OtaBoot` 仅做链接检查，刻意不做健康决策，禁止刷到实板。检查 ELF 时核对 `verifyRollbackLater` 为强符号且 `initArduino` 调用指向它。主机模拟的 `blinker_esp32_ota_boot_*` 仅验证状态分支和写入边界，不能代替实板首次启动、异常复位和回退验收。

### 可选的限时业务确认

在新应用中链接上面的 `BootPolicy.cpp` 后，可用一个 `blinker::ota::BootTrial` 管理首次启动。不要再并行调用底层决策函数。限时逻辑和健康标准须由应用显式选择，不随 OTA 接收器自动生效。

1. 在 `setup()` 开始处调用一次 `trial.begin(millis(), 120000U)`。本例给业务两分钟，合法期限为 1 至 2147483647 毫秒。重复调用不会延长期限。
2. 只有 `TrialState::Waiting` 需要判定。应用在主循环内检查业务后，调用 `trial.poll(millis(), verdict)`，传入 `TrialHealth::Waiting`、`Healthy` 或 `Failed`。仅期限内明确的 Healthy 才请求确认。失败或超时则请求回退，恰好到期时超时优先。主循环应持续运行，阻塞期间没有后台计时器代为决策。
3. 仅当回读成功时才返回 `HealthConfirmed` 或 `RollbackSelected`。选中回退仍需另行安排正常重启。无可用回退槽时拒绝回退，不能据此批准健康。`Refused`、`OutcomeUnknown` 和正在试运行的状态均应禁止新 OTA。常规启动的 `NotPending` 也不能代替实际写入前的分区和镜像检查。

[C3 双路配网及定时应用](../tests/arduino/C3DualTasksOtaBoot/README.md) 展示显式业务条件、限时判定和两组固件的启动钩子对照。该例使用临时测试策略，仅供离线编译。

## 回归

配置 CMake 时如能找到 Node.js 20 或以上版本，可执行以下离线联调。测试只使用临时 P-256 密钥和无执行代码的 C3 镜像。发送器的 TCP 连接由进程管道替代，`MaintenanceWindow` 与 `SignedReceiver` 使用实际源码，签名回调通过 Node 的密码库核验，模拟分区接收写入。覆盖同版和降级拒绝、损坏、断线、提交结果不明、回执丢失及无自动重投，也校验网关响应解码后的清单与正文入口。此测试不访问网关，无法验证实际网络、设备 Flash 和断电重启。

```sh
cmake -S tests/host -B build/ota-wire
cmake --build build/ota-wire --config Release --target blinker_signed_ota_wire
ctest --test-dir build/ota-wire -C Release -R "^blinker_signed_ota_wire$" -V
```

`node --test tests/host/test_signed_ota.cjs` 核对签名、目标、镜像结构和篡改拒绝。CMake 的 `blinker_signed_ota_tests` 覆盖关窗时零网络调用、静默连接、计时回绕、断网清退、分段、签名接入、截断、超时、锁冲突、错误写入以及最后一块校验。两个入口还会交叉验证读取中途断连、异常读数、摘要错误及最后一块写入失败后，同一接收器能处理重新授权的新传输。提交结果不明或已暂存时均拒绝再次提交。`blinker_firmware_trial_proof_tests` 保留现有试点证明回归。

本地验证时请在独立草稿生成测试公钥策略，使用测试设备配置并启用一次性实验触发，确保链接器保留 OTA 分支。可在 ELF 中检查 `DeviceKeyWifiProduct`、`SignedReceiver` 以及平台的 Update 入口。ESP8266 还要根据该板实际链接脚本的文件系统起点，减去当前完整草稿大小向上取整到 4096 字节后的占用，再核对候选固件的整扇区空间。完整草稿包括 eboot。ESP32 则应比较实际分区表和非运行槽大小，不可只看芯片型号。

## 参考固件的空间预算

以下是离线试编的应用 BIN 长度。示例使用合成策略，仅用于选型。签名与启动分区检查都无法替代现场确认。App 端热更新和设备端更新分别验收。

| 参考配置 | 应用字节 | 单槽或暂存字节 | 剩余字节 |
| --- | ---: | ---: | ---: |
| C3 双模、四任务及授权校验，按下述选项优化 | 1,663,904 | 1,703,936 | 40,032 |
| 经典 ESP32，原生 IDF NimBLE、四任务及授权校验 | 1,566,944 | 1,966,080 | 399,136 |
| ESP8266 NodeMCU 4M2M，配网及四任务参考 | 531,008 | 1,564,672 | 1,032,192 |

- C3 历史 CSV 有两个 `0x1a0000` 的槽。试点标记 `BLKC3O02` 还要求应用不超过 `0x198000` 字节。Arduino-ESP32 3.3.11、RISC-V GCC 14.2.0 的参考组合在原编译选项末尾追加 `-Oz -msave-restore`。仅在 C3 独立构建中用于草稿、Updater、Updater_Signing 和设备库的 17 个 C++ 翻译单元，保留原有链接选项、NVS 包装、认证及协议。只调整草稿和 Update 的实测仍超限。不要给其他芯片添加 RISC-V 选项。优化后网关余量 7,264 字节，按 4 KiB 向上取整后仅剩一个扇区。每次改版都要复核完整应用及运行时行为。
- 经典 ESP32 的 IDF 5.5.5 参考使用既有 NimBLE 组件重新链接。相对 `0x140000` 槽仍超出 256,224 字节。常规 WiFi Product 的编译结果不能证明该 BLE 组合适配旧板。更换分区布局不属于本应用 OTA 入口的能力。
- ESP8266 的剩余量按 531,008 向上对齐到 532,480 字节计算。参考链接符号中 `_FS_start` 的物理偏移为 `0x200000`，两个任务扇区在 `0x3f8000`、`0x3f9000`。未验证容量、布局和任务数据的板不能套用此结论。
