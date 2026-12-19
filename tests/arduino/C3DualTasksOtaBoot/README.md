# C3 双路配网、四路定时和 OTA 首次启动联调

本目录只做离线构建。使用核验过的 C3 运行环境和相同的临时测试公钥，分别重链普通启动与限时试运行两个应用。不生成发布清单或签名，不连接硬件。两个测试镜像都不能安装。

## 选择设备库版本

传入 `--stage` 可比较保留业务版的首启策略。验证新配网代码时使用 `--current`，要求当前 Git 提交中受跟踪的设备库源码、库属性和身份生成脚本无未提交改动。仅有共享的 C3 运行环境时，可省略 `--stage`，从当前示例构建两组应用。

使用 `--current` 时，两组均使用新生成的库身份和同一份重编的静态库。脚本核对公开配置和原始构建记录的摘要，重编 17 个实现单元，并检查两份链接结果是否都含连接后保存、候选槽选择和网络回退逻辑。缺少检查所需的符号会停止，即使未来工具链内联了函数，也需要重新确认调用关系。输出另含 `current/sources.json` 和 `comparison.json` 中的来源版本、清单摘要与静态库摘要。临时公钥不会签发固件。

## 试运行条件

本例沿用 power、GPIO13 高电平有效、双路配网、四路定时、网关 TLS、NVS 保护、受控维护和单次局域网接收窗口。它展示了一种**要求云服务及定时可用**的策略，离线优先的业务需要另行定义健康条件。

- 仅在首启状态为 `PENDING_VERIFY` 时检查业务健康。普通有效启动不作决定。
- setup 一开始记录 120 秒期限。业务启动失败、产品进入 Fault 或 GPIO13 读回与输出指令不符时报告失败。读回只能验证芯片引脚逻辑，无法证明外接负载工作。
- 产品处于 Active，网络、云通道、纯 STA 有效地址均就绪，无产品错误且能读到业务 UTC 时才开始观察。连续至少 5 秒且 UTC 前进至少 5 秒才报告健康。采样间隔超过 2 秒、就绪中断或 UTC 回退需重新观察。未到期限时仍允许短暂断网后恢复。
- 超时优先于同期健康结果。仅在旧槽仍可回退时选择回退，等待业务方安排重启。没有可用回退槽、结果不明或已选回退时不开放新的 OTA 窗口。业务确认成功后才能继续接收。判定依赖主循环轮询，阻塞或崩溃时还需引导程序及产品独立处理。
- 使用 `--current` 的试运行组还要求当前管理员与定时服务就绪。任务表为空且可用，或已有任务并可运行，才允许开始计时。旧库对照仍按原条件工作。构建检查同一份 ELF 的定时执行、保存、快照读写、存储函数，以及主循环到当前管理员和定时就绪检查的调用。普通启动组不能带入试运行调用。
- 业务检查没有验证云端每条指令、计时执行结果和外部负载。部署产品前还需评估当前业务与网络条件，核实实际引导程序、旧槽恢复能力及设备授权。

## 仅使用共享运行环境重建

使用共享的 `C3TypedRuntime-7ddf91b9` 工作目录。将 `$runtimeTarget` 指向其中的 `target`，保留同级的 `library` 公开配置及编译数据库引用的原 SDK 和 PubSubClient 头文件。使用 Windows、Python 3.12、Node.js 20+、Arduino ESP32 3.3.11、GCC 14.2.0 与 esptool 5.3.1。`$scratch` 为现有专用工作目录，输出需为它下面的新目录。

```powershell
python -I -B tests/arduino/C3DualTasksOtaBoot/test_build.py
python -I -B tests/arduino/C3DualTasksOtaBoot/build.py --sdk $esp32Package --runtime $runtimeTarget --current --scratch-root $scratch --output "$scratch/c3-trial"
```

脚本固定校验编译数据库、链接图、三份公开头、19 个平台与 NVS 对象、分区表和两份 SDK 更新器源码。两组统一使用当前的 `main.cpp`，普通版定义 `BLINKER_C3_ORDINARY_BOOT`，试运行版额外链接启动策略。两版都不会使用旧草稿、原设备凭据或旧业务库。此模式的 `retainedApplicationBytes` 为 `null`，与旧业务镜像的字节数不具备直接可比性。

查看 `comparison.json` 的 `layout.entries`，各项依次为分区类型、子类型、起始地址、长度与标志。两个槽各为 `0x1a0000` 字节，网关限额为 `0x198000`。同时核对 `roundedGatewaySlack`，它按 4096 字节向上取整。查看 `linkedFunctions` 核对双路配网、定时和 TLS 函数地址，查看 `otaCalls` 核对验签、目标槽检查、更新写入、启动分区选择和试运行的直接调用。检查绑定至实际 ELF 的 BIN，不能据此认定设备上的引导程序、配置或恢复动作已验证。

## 使用保留的业务构建重建

Windows，Python 3.12、Node.js 20+、Arduino ESP32 3.3.11、GCC 14.2.0 和 esptool 5.3.1。参数分别指向 ESP32 包目录、原运行环境的 target、保留的 C3 业务构建根目录和一个不存在的新输出目录。输入必须来自自己核实的本地编译产物，脚本会复用其中的编译参数和静态库。

```powershell
python -I -B tests/arduino/C3DualTasksOtaBoot/build.py --sdk $esp32Package --runtime $runtimeTarget --stage $businessStage --output build/c3-trial
```

- runtime 需有原编译数据库、链接图、分区表、NVS 包装、SDK 和平台核心对象。
- stage 需有 `app/lib/src` 与 `first-ota/work` 的原草稿、17 单元库、更新器对象、链接参数及校验记录。脚本只复用这些输入，公开测试密钥在隔离目录生成。缺少这些保留输入时不能用普通例程代替同业务对照。
- 两组使用所选模式的同一归档及编译配置。试运行组只替换草稿并直接链接 `../CompileEsp32OtaBoot/BootPolicy.cpp`，用当前版本的 `BlinkerEsp32OtaBoot.h` 覆盖编译目录中的旧头。结果记录在 `comparison.json`。临时公钥和编译时刻会影响哈希。
- 检查 `initArduino.log` 的直接调用地址和条件跳转。普通弱钩子返回 0，试运行强钩子返回 1，后者使控制流越过默认标记有效的调用。另检查 setup 中的启动检查和 loop 中的确认、回退调用。编译和反汇编证明调用关系，无法证明板上的实际引导程序已启用回滚。

不依赖留存编译目录的主机测试见 `tests/host/test_esp32_ota_boot.cpp`，可用 CMake 构建 `blinker_esp32_ota_boot_tests`，再用 CTest 的 `-R "^blinker_esp32_ota_boot_"` 运行。
