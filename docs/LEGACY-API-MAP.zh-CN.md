# 老用户迁移速查 · 从 Blinker 0.4.2 到设备库 V2

这份表按旧版 `blinker-library 0.4.2` 的函数和官方例程，列出用 **原生 V2** 实现同一用途的办法。旧版有些接口依赖接入方式、芯片和编译开关。表中「需另做」表示不能只换函数名就保留原效果。

## 先看最常用的五种情况

| 以前想做什么 | 旧写法或控件 | V2 选什么 | 在代码里怎么用 |
| --- | --- | --- | --- |
| 手机点一下，设备执行一次 | `BlinkerButton` 收到 `"tap"` | 无参动作 | `BLINKER_ACTION(click);`，用 `click.onInvoke(handleClick)` 接收 |
| 手机切换开关，设备回显实际开关状态 | `BlinkerButton` 的 `"on"`、`"off"` 或 `BUILTIN_SWITCH` | 可读写的 `bool` 属性 | `power.onWrite(setPower)` 接收布尔值，执行后 `power.report(actualPower)` |
| 只告诉手机「门开着吗」 | `Blinker.print("opened", …)` 或按钮回显 | 只读的 `bool` 属性 | `BLINKER_PROPERTY(opened, bool, blinker::readOnly());`，然后 `opened.report(isOpen)` |
| 把不同地方算出来的数显示在同一格 | `BlinkerNumber.print(x)`、`Blinker.print("temp", x)` | 一个只读数值属性 | 两个分支分别用 `temp.report(a)`、`temp.report(b)` |
| 在手机显示文字 | `BlinkerText.print(msg)` | 一个只读文本属性 | `message.report(blinker::StringView("Ready"))` |

**先决定手机要记住什么。** 要随时读到的值用「属性」，手机要求设备做一次的操作用「动作」，设备主动告知发生过一次的事情用「事件」。一个旧按钮可以同时有开关和单击两种用途，此时需要两个不同的名字。仅想用手机开灯、看温度，无需配置定时任务或自动化。

## 旧程序先编起来

库里有一份可选的 [Wi-Fi 兼容头](../src/BlinkerLegacy.h)。想保留原来的 `if`、变量和回调，可以先试这条路。想直接用原生 V2 的读者可以跳到下一节。

以原库的 `Button_WiFi.ino` 为例，在新版库根目录运行下面的命令。把第一行改成你的例程目录。生成的头只保存字段表和版本号，放在该例程旁边。编译时应只选择这一份新版库，使用与目标服务器匹配的 Wi-Fi 配置及依赖。

```powershell
$sketch = 'C:/Arduino/Button_WiFi'
python tools/legacy_manifest.py "$sketch/Button_WiFi.ino" --output "$sketch/LegacyFields.h"
Get-Content "$sketch/LegacyFields.h"
arduino-cli compile --fqbn esp32:esp32:esp32s3 --library . --build-property "compiler.cpp.extra_flags=-include `"${sketch}/LegacyFields.h`"" $sketch
```

在 Arduino IDE 中也可以在旧程序的 `#include <Blinker.h>` **之前**加一行 `#include "LegacyFields.h"`，保留原有的 `#define BLINKER_WIFI`。使用已有编译选项时把预包含参数追加到原选项。旧程序的 `auth` 要换成本设备 V2 DeviceKey，Wi-Fi 名称和密码按现场填写。使用原版示例的占位符可以编译，无法登录。勿把真实凭据提交到仓库。

| 原程序 | 兼容头实际怎么处理 | 何时要手改 |
| --- | --- | --- |
| `Blinker.print("temp", a)` 和 `Blinker.print("temp", b)` | 只有一个 temp 属性，在每次调用时读取当前值 | 不同读数都为数字时可显式选 `--field temp=Real`。一边传数字、一边传“传感器断开”时，分成读数与状态两个字段 |
| `BlinkerNumber` / `BlinkerText` | 只读数值 / 文本。双行文本用换行符合在一个属性里 | 需要单独排版时拆成两个属性 |
| `BlinkerButton`、`BUILTIN_SWITCH` | 可读写布尔值，收到命令后给旧回调传 `"on"` 或 `"off"`。由程序确认硬件后主动 `print` 回报 | 单击、长按、松开需要下文的动作。即使原例程能编过，这些分支也不会从布尔值自动触发 |
| `BlinkerSlider` | 可读写 32 位有符号整数，命令交给旧回调 | 旧控件的上下限、步长和单位要在原生属性里单独配置 |
| `Blinker.attachData(fn)` | 生成名为 `legacyInput` 的文本动作，只有调用此动作才会触发 fn | 不接管所有网络消息。需要结构化命令时请按用途拆分 |
| `icon`、`color`、`unit`、按钮文案、空参数 `print()`、`vibrate()` | 兼容调用返回 false，`Blinker.lastError()` 为 `UnsupportedFeature` | 样式放到 App 面板。振动效果需另做。调试日志只转到指定的串口，`debugAll()` 不开启协议跟踪 |

**只分析一个草图文件。** [生成器](../tools/legacy_manifest.py) 扫描常用控件、常量和分支，不执行用户代码，也不展开其他文件。遇到 `Blinker.print(sensorName, reading)` 这种动态名称，按可能的名字重复传入 `--field indoor=Real --field outdoor=Real`。可选类型有 `Bool`、`Int`、`UInt`、`Real`、`Text`、`Button` 和 `Slider`。`Input` 保留给 `legacyInput`。生成后应对照草图检查字段，改字段后重新生成，已接入设备按版本规划增加 `--revision`。不要用一个名字表示两种物理量。

未声明的键、类型不兼容、整数越界、非有限浮点数会被拒绝。检查调用返回值和 `Blinker.lastError()`。显式指定类型只决定字段类型，不把任意字符串强转成数字。旧程序中多个 `print` 按调用顺序上报，需要一次提交的关联值请用原生 `Blinker.report`。

**拆除方法**　移除编译选项或草图中的字段头引用，改用下面的原生写法。正常 V2 草图无需开启兼容层。库维护者可以移除 `src/BlinkerWiFi.h` 末尾的旧版条件包含、`src/BlinkerLegacy.h` 和 `src/BlinkerV2/arduino/internal/LegacyWiFiAdapter.h`。协议栈和各板卡实现无需改动。

### 已验证的范围

在 Arduino-ESP32 3.3.11 的 ESP32-S3 目标上，0.4.2 原例程 Hello、Button、TEXT 完成链接，Number、Print、Slider、Switch 编译为目标文件。[实编脚本](../tests/legacy/compile_examples.py) 会核对原文哈希和编译依赖。[主机测试](../tests/legacy/test_runtime.cpp) 通过内存传输把 V2 消息送入真实客户端，验证分支取值、类型边界、回调和回报。未将这些旧例程烧到板上，不能据此判断旧面板、云绑定、硬件接线或全部历史项目均可沿用。

## 一个可以直接改的 Wi-Fi 例程

沿用旧 `Hello_WiFi` 中的 `btn-abc` 和 `num-abc` 两个名字。这里把按钮设为开关，另外加一个单击动作给计数器加一。示例用内存模拟开关，未驱动 GPIO。填入 V2 设备密钥和 Wi-Fi 信息，实际接继电器时在 `setPower` 中控制硬件、读回状态后再上报。沿用名字只能帮助对应字段，旧设备凭据、绑定关系和面板配置仍需按 V2 接入流程核对。

```cpp
#include <Blinker.h>

BLINKER_PROPERTY_KEY(power, "btn-abc", bool, blinker::readWrite());
BLINKER_PROPERTY_KEY(count, "num-abc", uint32_t, blinker::readOnly());
BLINKER_ACTION(click);

bool actualPower = false;
uint32_t total = 0;

void setPower(bool requested) {
    actualPower = requested;
    power.report(actualPower);
}

void handleClick() {
    ++total;
    count.report(total);
}

void setup() {
    power.onWrite(setPower);
    click.onInvoke(handleClick);
    if (Blinker.begin("YOUR_V2_DEVICE_KEY", "YOUR_WIFI_SSID", "YOUR_WIFI_PASSWORD",
                      power, count, click)) {
        Blinker.report(power, actualPower, count, total);
    }
}

void loop() {
    Blinker.run();
}
```

`power` 是 C++ 里用的名字，`"btn-abc"` 是手机和协议看到的名字。两者相同时可简写成 `BLINKER_PROPERTY(power, bool, blinker::readWrite());`。在 `setup()` 里绑定回调，把所有属性、动作和事件交给 `Blinker.begin(...)`，在 `loop()` 里持续调用 `Blinker.run()`。`begin` 成功表示本地启动成功，云端连接看 `Blinker.status().cloudReady`。

[查看仓库里的基础例程](../examples/WiFiQuickStart/WiFiQuickStart.ino) · [查看原生 API](DEVICE_V2_CANONICAL_API.md)

## 一个名字可以上报几个变量吗

可以。**固定的是名字和数据类型，值可以每次重新计算。** 旧程序在多个 `if` 中往同一格显示不同传感器的读数，只要单位和含义一致，就保留一格。下面几段是独立片段，使用时把新增的属性一起传给 `Blinker.begin(...)`。

```cpp
BLINKER_PROPERTY(temp, float, blinker::readOnly());

void showTemperature(bool useIndoor, float indoorC, float outdoorC) {
    if (useIndoor) {
        temp.report(indoorC);
    } else {
        temp.report(outdoorC);
    }
}
```

如果数值和文字交替出现，例如正常时显示温度、断线时显示「探头故障」，把读数和有效性分开。避免把故障写成 `0`，也避免让图表混入字符串。

```cpp
BLINKER_PROPERTY(temperature, float, blinker::readOnly());
BLINKER_PROPERTY(sensorOK, bool, blinker::readOnly());

void updateSensor(bool valid, float celsius) {
    if (valid) {
        Blinker.report(temperature, celsius, sensorOK, true);
    } else {
        sensorOK.report(false);
    }
}
```

这里的故障分支保留上次读数，面板应同时展示有效性。如果原来只想显示一行人看的文字，也可以始终上报文本，但会失去直接按数字绘图、比较阈值的能力。

| 原来的写法 | 该怎样拆 |
| --- | --- |
| `print("temp", a)` 和 `print("temp", b)` | 含义、单位相同，用同一个属性，分别上报 `a` 或 `b` |
| `print("temp", 23)` 和 `print("temp", 23.6)` | 选能表达两种读数的类型，例如 `float`，上报前统一类型和范围 |
| `print("value", 温度)` 和 `print("value", 湿度)` | 拆成温度、湿度两个属性，各自保留单位，避免历史记录混在一起 |
| `print("temp", 23.6)` 和 `print("temp", "故障")` | 数值加有效性，或数值加故障文本。只用于显示可统一为文本 |
| `print("ch" + String(i), x)` | 通道数已知时预先声明各通道，运行时选对应对象。数量未知时先定义上限，或设计带通道号的自定义数据格式，接收端也要能解析 |

属性、动作、事件的协议名要唯一，使用非空 UTF-8 名字，最长 64 字节，不含 NUL。对象的生命周期要覆盖设备运行期，通常直接放在全局。不要在 `loop()` 临时注册新名字。改名字、类型或含义后要同步检查面板和引用这些名字的任务。

## `Blinker.print` 的重载逐项对照

以下按旧库普通 JSON 路径区分。`Blinker.print` 是通用发送函数，`BlinkerText.print` 是文本控件的方法，二者处理两个值的方式不同。

| 旧调用 | 旧版含义 | V2 原生做法 |
| --- | --- | --- |
| `Blinker.print(key, number)` | 数值重载按数字发送 | 声明数值属性，`reading.report(value)`。按符号、精度和范围选 `int32_t`、`uint32_t`、`float` 或 `double` |
| `Blinker.print(key, str)` | 字符数组、字符串按文字发送 | 声明 `blinker::StringView` 属性，用 `message.report(blinker::StringView(str.c_str(), str.length()))` 传 Arduino `String` |
| `Blinker.print(key, a, b)` | 把两项格式化，中间加一个空格，得到一个字符串 | 需要相同外观就先拼成一行，再上报文本。若两项要分别参与计算，则拆成两个属性 |
| `Blinker.print(value)` | 单参数格式化成无键文本 | 需要保留最后一条就给它起名字作文本属性，瞬时提示可用文本事件，串口日志用 `Serial.println(value)` |
| `Blinker.println(...)` | 相关重载转交 `print` | 按上面相同参数个数处理，不依赖自动追加换行 |
| `Blinker.print()`、`Blinker.printNow()` | 空内容发送与立即提交旧缓冲是两条路径 | 状态准备好后直接 `property.report(value)` 或一次 `Blinker.report(p1, v1, p2, v2)`。不依赖旧自动拼包或空调用刷新 |
| `printArray`、`printObject`、`printJson` | 直接传数组、对象或整段 JSON | 固定字段拆成属性。确实要整段传输可约定文本或 `blinker::ByteView`，接收方需自行解码，不自动生成子控件 |
| `printNumArray` | 旧本地存储相关分支中的数字数组处理 | 核对历史数据用途，按需另做存储与补传。数组不会自动变为多条属性历史记录 |
| 多个控件连着 `print` | 多次调用可能被旧协议合并发送 | 同一批状态明确写成 `Blinker.report(p1, v1, p2, v2)`，同一次状态更新。事件、动作单独处理 |

**字符串的长度按字节计算。** `StringView` 和 `ByteView` 借用传入的数据。回调中要把文字留到以后使用时，先复制所需字节，不要只保存指针。动态字符串用实际长度，避免把整个缓冲区容量当作有效长度。

## 旧控件逐项对照

| 旧对象或方法 | V2 推荐表达 | 需要注意 |
| --- | --- | --- |
| `BlinkerButton.attach`、`.print("on")`、`.print("off")` | `bool` 可读写属性，`onWrite` 收请求，`report` 回报执行后的值 | 仅显示开关状态用只读。旧回调收到的是字符串，V2 的布尔回调直接收 `bool` |
| `BlinkerButton` 的 `"tap"`、`"press"`、`"pressup"`、自定义命令 | 单击用动作。按下、松开可分两个动作，或用一个带参数动作表达命令 | 保留每次触发，不把单击和按下都强转为 `true`。需要知道此刻是否按住时再加状态属性 |
| `BUILTIN_SWITCH`、`BlinkerSwitch.state(...)` | 显式声明 `bool` 属性并绑定回调 | 旧 `state(...)` 可只改本地缓存。V2 本地赋值和主动上报也要分清 |
| `BlinkerNumber.print(n)`、`.unit(...)` | 数值属性。需要单位、范围、步长时用 `rangedProperty` | 保留数字类型，避免把 `23.6℃` 直接作为数值上传 |
| `BlinkerSlider.attach`、`.print(n)` | 带范围的可读写数值属性 | 旧回调常收 `int32_t`，按真实上下限和步长配置，执行后上报实际档位 |
| `BlinkerText.print(a)`、`.print(a, b)` | 一个或两个只读文本属性，两个字段用批量上报 | 普通 JSON 下两项分别是 `tex` 和 `tex1`。旧静态 TLV 分支只转发第一项。先核对旧程序实际显示 |
| `BlinkerInput.attach`、`.print(text)` | 可编辑内容用可读写文本属性，提交一次的指令用带文本参数的动作 | 自由输入限制最大长度，有限选择可用 `enumTextProperty` |
| `BlinkerRGB.attach`、`.brightness`、`.print(r,g,b[,brightness])` | R、G、B、亮度分别用数值属性并批量上报，或约定一个整型颜色值加亮度 | 约定通道次序、范围和亮度。若必须整组一次写入，另设计带参动作并验证格式 |
| `BlinkerJoystick.attach` | 上报位置用 X、Y 两个数值属性，一次下发整对坐标可用带参数动作 | 约定中心点、范围和松开行为。两次单独写入不保证同时到达 |
| `BlinkerImage.attach`、`.getNum()`、`.print(index)` | 图片序号属性，或选择图片的动作 | 图片列表及资源仍由显示端管理，设备上报序号不会上传位图 |
| `BlinkerTab`、`BlinkerTable`、`tab_0…4`、`table_0…4` | 单选用序号或枚举文本，多选用布尔属性组或约定的位掩码 | 核对旧代码是否组合了多个位。面板布局和页签切换需另做 |
| `.icon`、`.color`、`.text`、`.textColor`、`.content`、按钮无参 `.print()` | 样式在面板配置，有业务含义的内容另建属性 | 旧按钮无参发送可只更新外观。不要误当一次点击或一次开关变化 |
| `BlinkerRealTimeData.saveData`、`.print()`、`attachRTData`、`sendRtData`、`printRtData` | 实时查看用 `blinker::realtime(...)` 与 `onSample`，正常状态变化用 `report` | 实时采样有请求和有效期。历史保存、查询和图表展示还要看服务与面板能力 |

常见约束可以写在属性声明上。下面分别是亮度、提示文字和按需读取的数值。

```cpp
BLINKER_PROPERTY(brightness, int32_t,
    blinker::rangedProperty(blinker::PropertyMode::ReadWrite,
                            0, 100, 1, blinker::StringView("%")));
BLINKER_PROPERTY(message, blinker::StringView,
    blinker::textProperty(blinker::PropertyMode::ReadOnly, 96U));
BLINKER_PROPERTY(liveValue, float, blinker::realtime(1000U));
```

声明只读属性时，`blinker::readOnly()` 等价于 `blinker::property(blinker::PropertyMode::ReadOnly)`。可读写则用 `blinker::readWrite()`。需要限制上下限、步长、单位时选 `rangedProperty`，限制文本或字节长度用 `textProperty`，只允许列举的文字选项用 `enumTextProperty`。同一个属性只需按用途选择一种配置。

`liveValue.onSample(readValue)` 中的 `readValue` 应为不带参数、返回 `float` 的函数。这里的 `1000U` 是采样间隔下限，想每秒固定执行一次应使用本地定时器。

## 收指令、回报状态和通知

| 旧用法 | V2 对应入口 | 迁移时的选择 |
| --- | --- | --- |
| `Button.attach(callback)`、`Slider.attach(callback)` | `prop.onWrite(callback)`，回调签名 `void callback(T value)` | 需要保存和显示的目标值用属性。核对执行结果后再 `report(actual)` |
| 旧回调里判断指令格式、拒绝越界值 | `prop.onWriteChecked(callback)`，回调返回 `blinker::Result` | 需要让调用方知道失败原因时使用，可配合属性范围约束 |
| `Blinker.attachData(callback)`、旧字符串命令分发 | 无参用 `BLINKER_ACTION(name)`，带参数用 `BLINKER_TYPED_ACTION(name, T)`，再 `onInvoke` 或 `onInvokeChecked` | 旧函数可接收未匹配控件的输入。先列出命令，再按用途拆分。V2 不会自动把旧 JSON 交给同一个兜底回调 |
| 本地保存上次控件值 | 实际硬件或业务变量为准，`prop.current(out)` 可读已记录的属性值 | 检查返回结果。属性缓存不会代替硬件读回，也不保证断电保存 |
| `Blinker.attachHeartbeat` | 初始化后上报快照，变化时 `report`，确有周期需求再加定时器 | 旧心跳回调时机没有一对一替代。无需在每次 `loop` 中重发所有值 |
| `Blinker.attachSummary` | 把摘要作为文本属性，或把关键状态拆成可显示的属性 | 原首页摘要样式和触发时机需要面板支持 |
| `Blinker.notify`、`Blinker.vibrate` | 设备可发事件。手机显示提示或振动需要 App 处理 | 没有直接替代手机振动、通知权限的设备函数 |
| `Blinker.push("内容")` | 在 V2 程序全局声明 `BLINKER_ALARM(alert);`，将 `alert` 加入 `Blinker.begin(..., alert)`，在越过阈值时调用 `Blinker.push("温度过高")` | 只向已协商的云端发送 `alarm` 文本事件，网关需支持向所有者投递。直接调用 `alert.emit("内容")` 仍会广播给获授权的本地观察者。返回成功只代表本地发出。断网不补发，详见 [WiFi 报警示例](../examples/WiFiAlarmQuickStart/WiFiAlarmQuickStart.ino)。旧兼容层保持原有行为 |
| `sms`、`wechat`、`eventWarn`、`eventError`、`eventMsg` | 用 `BLINKER_EVENT(name, T)` 加 `name.emit(value)` 表达发生的事情，无参数用 `BLINKER_VOID_EVENT(name)` 和 `name.emit()` | 短信、微信、告警等级及收件人要另配服务。发出事件不保证送达手机 |

## 时间、定时器和自动化

| 以前的需求 | V2 入口 | 行为差异 |
| --- | --- | --- |
| `Blinker.delay(ms)`、延时关闭 | `#include <BlinkerTimer.h>`，使用 `timers.setTimeout(ms, callback)` | 让 `loop()` 继续运行，回调只执行一次 |
| `BlinkerTicker.attach(seconds, callback)`、`detach` | `setTimeout`、`cancel(handle)` | 旧接口以秒计，V2 以毫秒计，转换时留意整数范围 |
| 每隔一段时间跑一次 | `timers.setInterval(ms, callback)` | 调用 `timers.run()` 才会调度，本地定时器重启后丢失 |
| `Blinker.time()`、`setTimezone`、`hour`、`minute`、`wday` 等日历函数 | 启动前 `Blinker.enableTime()`，之后 `Blinker.time(utc)` 读取 `uint64_t` UTC 秒，`Blinker.timeStatus(snapshot)` 查询状态 | 先检查是否取得有效时间。时区、星期编号、日期拆分需另做，勿直接当作本地时刻 |
| `startTime()`、`runTime()` | 已运行多久可用 `millis()` 记录起点并计算无符号差值。需要开机时刻时，在首次取得有效 UTC 后扣除已运行秒数 | 旧 `startTime()` 是开机时间戳，`runTime()` 是运行秒数。长时间运行要处理计数回绕 |
| `loadTimer`、`deleteTimer`、`deleteCountdown`、`deleteLoop`、`deleteTiming`、`countdownState`、`loopState`、`timingState` | 固定逻辑用本地定时器。需要手机管理的任务请看 `Blinker.enableTasks(...)` | 没有直接接收旧任务数据或删除旧计划的同名替代。任务格式、授权、存储都要重新核对 |
| `autoInit`、`autoInput`、`autoRun`、`autoPull` | 同一块板上的条件判断可直接写在业务逻辑中，跨设备联动需配服务或控制端 | 不会自动导入旧规则 |

一个本地定时器只要在循环里调度即可。将下列逻辑合入已有 `setup()` 和 `loop()`，保留原来的设备初始化。

```cpp
#include <BlinkerTimer.h>
blinker::Timer<4> timers;

void installTimer() {
    auto handle = timers.setTimeout(5000U, handleClick);
    if (!handle.valid()) {
        // 没有成功安排执行，检查定时器容量和参数。
    }
}

void pollDevice() {
    Blinker.run();
    timers.run();
}
```

在开头的 Wi-Fi 例程中，`setup()` 启动成功后调用一次 `installTimer()`，用 `pollDevice()` 替换原 `loop()` 里的 `Blinker.run()`。五秒后计数加一。

**什么时候需要 `enableTasks`？** 只有需要授权端安排设备任务时，才在 `begin` 前用 `Blinker.enableTasks(power)` 明确允许任务控制哪些可写属性。这些属性要绑定写回调并传给 `begin`。开启能力本身不会创建任务，还需要匹配的设备配置与授权端。参考 [ESP32 任务示例](../examples/Esp32SoftApTasksQuickStart/README.md) 和 [R4 任务示例](../examples/R4TasksQuickStart/README.md)。

## 连接、配置和设备维护

| 旧用法 | V2 对照 | 需要留意 |
| --- | --- | --- |
| `BLINKER_WIFI`、`BLINKER_MQTT`、`Blinker.begin(auth, ssid, password)` | `#include <Blinker.h>`，`Blinker.begin(deviceKey, ssid, password, ...)` | 在 Wi-Fi 参数后列出全部交互对象。使用 V2 接入凭据 |
| BLE、Wi-Fi 加蓝牙配网 | [纯蓝牙例程](../examples/BleQuickStart/BleQuickStart.ino)、[Wi-Fi 加蓝牙例程](../examples/WiFiBleQuickStart/WiFiBleQuickStart.ino) | 分别使用 `<BlinkerBLE.h>`、`<BlinkerWiFiBLE.h>`。配网和直连支持取决于板型、构建配置及 App |
| `Blinker.run()`、`connect`、`connected`、`disconnect` | 循环调用 `Blinker.run()`，读 `Blinker.status()`，停止用 `Blinker.end()` | `started`、`networkReady`、`cloudReady`、`localReady` 分别表示启动、网络、云端、本地通道。按需要判断 |
| `BLINKER_DEBUG.stream(Serial)` 等调试输出 | `Blinker.debug(Serial)`、`Blinker.noDebug()`、`Blinker.printDiagnostics(Serial)` | 查最近错误可用 `Blinker.lastError()`、`Blinker.lastErrorText()`。不要记录设备密钥 |
| `Blinker.reset` 或重配网络 | `Blinker.switchProvisioning(...)`、`resetNetwork()`、`resetAccess()` 分开选择 | 切换配网方式、清网络配置、撤销控制授权是不同操作。不要把断线重连改成自动清配置或撤销授权 |
| `loadOTA`、`ota`、`checkOTA`、`updateOTAStatus`、`otaStatus` | [ESP 签名升级说明](ESP_SIGNED_OTA.md) 和 [Wi-Fi OTA 例程](../examples/EspWiFiOtaQuickStart/EspWiFiOtaQuickStart.ino) | 核对芯片、分区、签名与升级窗口。旧云端 OTA 地址、触发命令和镜像不能直接套用 |
| ESP AT、蜂窝、网关、Mesh、PRO 等接入模式 | 逐项核对 V2 平台支持和示例 | 不能从 Wi-Fi 例程推断旧传输层或配网协议可用 |

## 位置、云数据、语音和其他功能

| 旧接口 | V2 原生可承担的部分 | 需要另做或重新确认 |
| --- | --- | --- |
| `Blinker.coordinate(longitude, latitude)` | `BLINKER_LOCATION(position);`，传给 `begin` 后调用 `Blinker.location(position, latitude, longitude, sampledAtMillis)` | **经纬度顺序反过来**。V2 先纬度后经度，传入 WGS84 坐标和实际采样时刻的 `millis()`。见 [位置输入说明](DEVICE_V2_LOCATION_INPUT_API.md) |
| `gps`、`lat`、`lang`、`attachAhrs`、`detachAhrs`、`ahrs` | 已有的传感器读数可上报为位置或普通属性 | 手机 GPS、姿态订阅和传感器采集要有独立数据源 |
| `dataStorage`、`timeSlotData`、`textData`、`jsonData`、`dataUpdate`、`dataGet`、`jsonDataGet`、`dataDelete` | 上报当前状态或发事件 | 原有云存储、补传、按时间查询、删除和历史图表需服务支持。`current(out)` 只解决当前值 |
| `configUpdate`、`configGet`、`configDelete`、`attachConfigGet`、`attachDataGet` | 可编辑设置拆成可读写属性，命令拆成动作 | 跨重启保存、云端同步和权限需单独设计 |
| `weather`、`weatherForecast`、`air` 及对应回调 | 如果已经取得数据，可用属性展示 | 气象数据源、地区查询和服务权限需另接 |
| `BlinkerBridge.attach`、`.print`、`attachBridge`、`bridgePrint` | 各设备分别提供属性、动作与事件 | 跨设备路由、身份授权、转发和联动由有权限的控制端或服务完成 |
| `BlinkerAliGenie`、`BlinkerDuerOS`、`BlinkerMIOT` 的 `attachPowerState`、`attachBrightness`、`attachQuery`、`powerState`、`brightness`、`print` 等 | 开关用 `bool`，亮度用范围属性，场景用动作，执行完成后上报实际状态 | 对应天猫精灵、小度、小爱同学还需各平台的品类映射、授权、查询和回执接入。只声明属性不会自动接通语音平台 |
| `attachVariable`、`attachArray`、`attachBytes`、`setTlvMode`、`setTlvSendPolicy`、`setFieldDelta`、`enableTlvLocalStorage` | 显式声明属性，原始字节可用 `blinker::ByteView` | 旧字段号、TLV 编码、增量策略、本地持久化与 V2 没有通用的一对一替换 |

## 用旧例程自查

从旧版 `examples` 目录挑与项目最接近的例程，先找出每个名字在**所有分支**中的读写用途，再按表对照。

| 旧版例程 | 迁移后要核对的行为 |
| --- | --- |
| `Blinker_Hello/Hello_WiFi` | `btn-abc` 收到什么指令、`num-abc` 在什么条件下加一。旧 `attachData` 的触发条件要单独判断，不能默认等于按钮点击 |
| `Blinker_Widgets/Blinker_Print/Print_WiFi` | 检查收到数据后上报的 `millis` 是否仍是数字。另有单参数或三参数 `print` 时再按上表处理 |
| `Blinker_Widgets/Blinker_Button/Button_WiFi` | 开关、单击、按下、松开和自定义命令逐一核对，别漏掉只改样式的分支 |
| `Blinker_Widgets/Blinker_TEXT/TEXT_WiFi` | 对比 `Text1.print("os time", BlinkerTime)` 的两段文字与 `Blinker.print("millis", BlinkerTime)` 的数字 |
| `Blinker_Widgets/Blinker_Number/Number_WiFi`、`Blinker_Widgets/Blinker_Slider/Slider_WiFi` | 核对最小值、最大值、单位、步长、回调和实际状态回显 |

迁移完成后，分别检查上电初值、手机写入、设备主动变化、断线重连、错误输入和重启后的状态。编译能发现接口和类型问题，手机显示、双向控制与外部服务还需逐项验证。

本表的旧版依据为 `src/Blinker/BlinkerApi.h`、`src/Blinker/BlinkerProtocol.h`、`src/Functions/` 与上述示例。V2 对照可继续查阅 [用户 API 快速入门](DEVICE_V2_USER_API_AND_LLM_QUICKSTART.md)、[交互对象实现](../src/BlinkerV2/api/Interactions.h) 和 [库首页](../README.md)。
