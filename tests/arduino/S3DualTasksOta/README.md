# ESP32-S3 双路配网、定时与签名更新

这是一份离线组合构建，用来检查最终程序是否真的保留了各项功能。不能安装到设备。草稿使用合成的配网码和测试 MAC，软件属性不绑定实际 GPIO。测试用私钥只在 Node 进程内存在，运行结束后丢弃。

## 构建

需要 Arduino CLI 1.3.1、Arduino-ESP32 3.3.11、PubSubClient 2.8、Xtensa 2601、Python 3.12 和 Node。配置文件旁的 `.arduino-data` 存放以上 SDK。使用已核对的 S3 维护模式公开配置目录，包含构建脚本指定摘要的三个公开头文件。选择新的短输出路径，不能有空格。实际编译源来自当前工作树中 Git 已跟踪的 `src` 和 `library.properties`。

```powershell
$probe = 'tests/arduino/S3DualTasksOta'
node "$probe/run.cjs" --cli $cli --config $config --profile $publicHeaders --output $newDirectory
python -I -B "$probe/test_check.py" $newDirectory
```

运行器不接受真实设备、签名私钥或用户配网资料。它在新目录准备临时策略、编译并签名验证应用。请保留 `inputs.json`、`signature.json`、`verification.json` 和 `compile.log`。随机公钥会改变镜像摘要。

## 验收范围

- 使用同一份官方配置和全局宏编译 17 个库实现单元与 3 个草稿单元。检查两种配网方式、授权维护、设备证明、任务处理及快照读取、TLS、NVS 保护和签名接收器在最终 ELF 中的符号。
- 检查最终分区二进制与 S3 16 MiB 参考布局一致。两个应用槽分别从 `0x10000` 和 `0x400000` 开始，容量均为 3 MiB。检查应用头、原始镜像、扇区对齐后的余量和编入的序号、标记及公钥。
- 反汇编确认 `initArduino` 实际调用延迟确认钩子。测试程序不会确认健康、执行回退或重启。在真实产品中，必须先定义首启业务检查与结果处理，再按 [启动确认说明](../../../docs/ESP_SIGNED_OTA.md) 接入。
- 测试程序只为保留链接路径模拟一次开窗请求。交付固件需要实际授权入口，必须替换测试配置并核对真实板卡、布局和恢复材料。手机端的模式切换指令、射频、断电恢复和实板回退需要单独验证。
