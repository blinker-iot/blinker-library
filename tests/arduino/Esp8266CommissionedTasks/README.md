# ESP8266 已配网设备接续 Tasks4

这个独立示例面向曾用 `Esp8266NetworkStarter` 完成配网的同一块板。它复用本地实例和网络配置，保留原来的签名维护窗口，给 `power`、`duty` 两个内存属性接入定时。没有 GPIO 输出、按键、配网热点、EEPROM 回退或新账号注册。它不会更改现有 V1 固件。

## 使用前核对

- 仅适用已经确认归属的 4 MiB、4M2M、DOUT、40 MHz Flash、80 MHz CPU 布局。应用和升级暂存位于前 2 MiB，文件系统结束于 `0x3f6000`。网络和实例占 `0x3f6000`、`0x3f7000`，Tasks4 占 `0x3f8000`、`0x3f9000`。从 `0x3fa000` 起保留空隙、原 EEPROM 和 SDK 区。不得覆盖仍在使用不同文件系统边界的设备。
- V1 不初始化任务区。任务区未准入时，接续示例保持签名维护模式。若要首次准入，先在独占维护流程核验板卡、分区归属、网络实例、授权和上次操作结果。单独的 `AdmitBlankTasks.h` 仅供该流程调用，不编入业务固件。只对两个完整扇区均已擦空的媒体提交一次空白准入，并读回核对。它不能清空既有资料、恢复未知写入或建立账号权限。失败或失去回执时停止，禁止重放。
- 业务端须独立获得本板设备根密钥、当前所有权范围、云会话与 MQTT 的 TLS 信任锚、任务签名公钥。首次任务准入没有绑定任何账号，业务权限仍经原任务管理服务验证。已有任务必须同时匹配当前本地实例、当前范围和从实际 DeviceKey 计算的根摘要。已退役、无效、归属不明、残缺或含未知尾部的任务区保留原样。
- 已验证网络可用且任务材料或任务区不满足条件时，只启动原网络维护模式。板卡、网络实例或 OTA 策略不匹配时停止。仅首次验证纯 STA 地址与实际网络后尝试开放 TCP 3233，窗口 60 秒。签名镜像接收期间暂停业务写入，暂存成功或提交结果未知时不自动重启、不再运行任务。使用 eboot，无双槽回退。

## 私有构建边界

仅在受控构建目录提供 `BoardContinuation.h` 和库级配置。定义 `bool loadContinuation(ContinuationConfig&)`，先核对已封存的本板 MAC、本地实例、原 OTA 公钥及布局标识 `B8266A01`、严格递增的当前序号。禁止使用新生成的替代实例或把 OTA 签名密钥用作任务密钥。核实授权后才填写 `scope` 和 `deviceKey`。未获业务材料时保留这两项为零。不得使用已配对的其他板卡资料。私钥不进入工程或镜像。

全库使用与 `Esp8266SetupTasks` 相同的显式任务配置、TLS、独立原子区与链接符号，另启用 `BLINKER_ESP8266_COMMISSIONED_TASKS=1`。不启用 `BLINKER_ESP8266_BOOTSTRAP_WINDOW`，不使用编译检查专用头签发。这些私有输入和设备端维护操作均不在此示例中提供。

## 离线验证

用预装的 Core 3.1.2、PubSubClient、Arduino CLI 与 Xtensa objdump 运行以下命令。编译检查强制禁用设备配置，不加载任何真实资料，不生成可安装版本。

```text
python tests/arduino/Esp8266SetupTasks/compile.py --atomic-ota --commissioned --cli <arduino-cli> --config-file <local-config> --pubsub-library <PubSubClient> --objdump <xtensa-lx106-elf-objdump> --build-path <isolated-output>
cmake -S tests/internal/esp8266_atomic_bank -B <host-output> -DBLINKER_ATOMIC_BANK_CORE_LIBRARY=<portable-core-library>
cmake --build <host-output> --config Release --target continuation
ctest --test-dir <host-output> -C Release -R esp8266_commissioned_tasks -V
```

`layout-check.json` 核验编译目标、地址、实际存储转发以及任务和签名接收代码。主机回归以同布局的模拟 NOR 运行 V1 网络存储、首次任务准入、业务接续检查和真实任务引擎，覆盖逐字节断电、跨实例和跨范围、记录尾部、重启授权等待与倒计时中断。真实账号签发、空闲内存、TLS 会话、无线链路、任务投递和 eboot 启动必须在后续获准的实板窗口核验。
