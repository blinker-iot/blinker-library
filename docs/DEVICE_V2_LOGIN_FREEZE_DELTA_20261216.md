# DeviceKey 登录与任务确认源码差异复核

核对设备库 `352731a3`，对照本地浅历史起点 `8342188a`。**登录冻结和任务确认冻结仍待审阅，保留原始记录。** 本文记录可复查的差异及验证范围，不授予发布、设备接入或凭据变更许可。

## 两份冻结记录如何关联

- `tests/freeze/device_key_cloud_login.sha256` 为 v53。架构检查按 `login_freeze_digest` 归一化实现文本，排除 include 布局、指定架构包装、空行和行尾空白。24 项里有 11 项不同。DeviceKey Session 合同、会话证明与黄金向量未出现本轮摘要差异。
- `tests/freeze/task_service_confirmation.json` 使用 SHA256-LF，仅统一换行。19 项中有 16 项不同。原始 v53 清单本身仍匹配此处的 `7d4025aa…6271db7`。外层还匹配 `LocalAccessCloudTransport.h` 和 `TaskCloudTransport.h`。
- `tests/architecture/test_release_freeze_review.py` 固定了 2026-11-03 的两条嵌套改动和其余 22 条登录项、18 条源码及测试摘要。原 `formalAdmission` 为 false。替换 v53、改写以前的审阅或跳过该检查都会丢失原证据。

## 逐文件定位

| 登录文件 | 浅历史内的相关提交 | 核到的变更 |
| --- | --- | --- |
| `BlinkerFacade.h` | `a5d712c6`、`2cdc534d` | 双通道配网任务选择器和切换意图 API，随后增加 ESP8266 内部四任务开关 |
| `HttpDeviceKeySessionProvider.h` | `e46425dd` | 声明带同步提交前回调的轮询入口，向会话成功分支传入回调 |
| `HttpDeviceKeySessionProvider.inc` | `e46425dd` | 凭据替换前处理旧连接，回调后复核运行、联网、HTTP 完成态和凭据代次，延迟仍要求旧凭据有效 |
| `ManagedMqttTransport.h` | `e46425dd` | 新增临时提交上下文，引用同一轮剩余传输预算 |
| `ManagedMqttTransport.inc` | `e46425dd` | 普通轮询也处理旧连接入站帧，凭据提交前再次分配剩余预算，退出后复核网络状态 |
| `MqttFrameTransport.inc` | `e46425dd` | 底层 MQTT 回调触发停机或断网后立即返回 |
| `WiFiProduct.h` | `e46425dd` | UNO 显式管理与安全通道配置先加载已存网络。仅核实为空时才写后备网络，其他配置保持原提交路径 |
| `UnoR4WiFiProduct.h` | `e46425dd` | 组合任务扩展和内部安全通道或网络管理扩展 |
| `Esp32WiFiProv.h` | 起点已不同，`a5d712c6` 继续修改 | 双通道窗口归属、原子状态、停止完成与可选维护入口 |
| `Esp32WiFiProv.ipp` | 起点已不同，`a5d712c6` 继续修改 | 配网关闭、活动回调排空和本机管理器退出证明，维护及双通道处理 |
| `Esp32WiFiBLEProduct.h` | 起点已不同，`a5d712c6`、`e46425dd` | 配网模式切换、管理任务及授权证明、共享配网 PoP，以及按配置生成固件试点证明 |

另需核对外层任务确认记录。去掉与登录清单重叠的 HTTP 和 Managed MQTT 四项后，还包括 `ISessionProvider.h`、`Messages.h`、`TaskAuthorityContract.h/.inc`、`TaskCommandAdapter.h/.inc`、`TaskManagementContract.h/.inc`、`TaskManagementSession.h`、`DeviceRuntime.inc` 和 HTTP 会话、任务管理会话的两个测试文件。变动涉及会话提交时机、协议能力、类型化授权、列表读取和任务证明。原有只允许精确服务持久确认 MAC 触发成功的规则须保留。

## 证据缺口

既有[交付记录 §20.2](DEVICE_V2_CORE_DELIVERY_AND_STABILITY_EXECUTION_PLAN.md)已经说明三项 ESP32 文件和 `DeviceRuntime.inc` 存在早期差异。本次从本地可达 Git 对象找到了 `Esp32WiFiProv.ipp` 匹配 v53 归一化摘要的对象 `4502b011e6ccbf1b9dcb7d3b75d1760956ca98f1`。其余两份头文件和运行时实现未在已核对本地对象及公开参考源码中找到原摘要。不能仅凭后续提交的差异说明推定早期差异已获得认可。

同目录服务仓 `4641906b` 快照的 102 项确认输入中有 19 项不同。原联合检查从 `packages/device-v2-protocol/src/index.js` 开始失败。跨仓确认仍需补齐旧源码或由责任方按新的独立版本审阅现有改动，保留旧版记录和正式准入状态，并比较实际服务的确认 MAC、超时和 CAS 语义。私有签名和黄金向量的发布权限仍按原流程核对。

## 本地复查

在库根执行以下命令，无需联网、账号或开发板。

```text
python tests/architecture/check_device_v2.py
python -m unittest discover -s tests/architecture -p "test_*.py"
python tests/release/check_release_profile.py
python tools/build_arduino_release.py --check-only
python -m unittest discover -s tests/release -p "test_*.py"
node ../aily-blinker-services/scripts/check-task-service-confirmation-freeze.js --library-root .
```

Windows 上可将当前进程的 `ARDUINO_DIRECTORIES_DATA` 指到已安装的 Arduino 数据目录，使用 `packages/arduino/tools/arm-none-eabi-gcc/7-2017q4/bin` 执行原编译器检查。LOC-2 的三个源文件保持原始 LF 字节和原清单，配网测试覆盖双通道及两条固定通道，候选 CI 仍逐行校验传入条件、依赖和权限。主机回归覆盖登录、凭据更新、签名、配网、任务确认和存储。以上检查各自独立，不能代替现场接入或发布批准。
