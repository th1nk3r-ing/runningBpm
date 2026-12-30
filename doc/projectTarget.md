# 🏃 专业级跑步节拍器 (RunBeat Pro) 设计方案

### 1. 核心架构：跨平台 "Core + Shell"

将音频运算与系统驱动分离。核心逻辑由 C++ 编写，确保在 Android (AAudio) 和 iOS (AudioUnit) 上算法行为完全一致。

* **Shared Core (C++17)**：处理相位计算、采样生成、混音、限幅。
* **Platform Shell**：处理系统级权限、音频流开启（Exclusive Mode 降级逻辑）、保活策略。

---

### 2. 音频引擎设计：相位累加器 (Phase Accumulator)

为消除跨回调边界的非整数采样点累积误差，引入相位累加模型。与每个 callback 内重置帧计数不同，本方案维护一个跨 buffer 的连续相位，确保节拍触发永远落在正确的绝对采样点上。

* **原理**：定义一个 `double` 类型的相位 $phase \in [0.0, 1.0)$。
* **增量公式**：每一个采样点步进的相位量 $\Delta\phi$ 为：

$$\Delta\phi = \frac{BPM}{60.0 \cdot sampleRate}$$

* **触发逻辑**：在 Buffer 的 `per-sample` 循环中累加。当 $phase \ge 1.0$ 时，触发 Tick 事件，并执行 $phase -= 1.0$。节拍声由事件驱动开始播放，播放完毕后对应声道的输出静音。

---

### 3. 实时安全 (Real-time Safety) 模块

音频回调线程（Audio Thread）具有极高的优先级，任何阻塞都会导致爆音（Glitch）。

* **Lock-free 参数交换**：
  * 使用 `std::atomic<double>` 传递 BPM 和音量系数（实际工程中若平台不支持浮点原子无锁，可替换为 `atomic<int64_t>` 传递位模式）。
  * 严禁在回调中使用 `mutex`、`printf` 或任何内存分配（`new`/`malloc`）。
  * **唯一例外**：每拍观测打点 `RunBeat-Beat`（见 §11.4）。它是验证打点精度的量测工具而非业务日志，约束条件被单独收紧，不得作为其它日志进入回调的先例。

* **双缓冲参数状态 (Double Buffering)**：对于复杂的设置变更，使用双缓冲结构，确保采样期间参数的原子性一致。
* **抗抖动渲染**：逻辑必须封装在 `for (int i = 0; i < numFrames; i++)` 循环内，彻底杜绝回调边界抖动（Callback Boundary Jitter）。

---

### 4. 音频处理链路 (Audio Pipeline)

```text
[相位事件触发] ──→ [Tick 采样播放器] ──→ [Gain] ──╮
                                                    ├──→ [内联混音] ──→ [硬限幅 ±0.97] ──→ [Output]
[事件触发] ────→ [Chime 采样播放器] ──→ [Gain] ──╯
```

* **事件驱动播放**：Tick 由相位累加器触发，Chime（整点报时等）由外部异步事件触发。每个播放器维护独立的读指针，播放完毕后输出静音。
* **内联混音**：在 `AudioEngine::OnAudioCallback` 的逐帧循环内联混音。公式：$S_{out} = (S_{tick} \cdot G_{m}) + (S_{chime} \cdot G_{c})$。
* **硬限幅**：`Limiter::ProcessHard` 在输出前将峰值 clamp 到 ±0.97，保留 click 瞬态（`Limiter::Process` tanh 软限幅仅测试使用）。
* **资源预处理**：音频素材（WAV）在加载阶段即重采样至硬件原生采样率（如 48kHz），避免实时重采样损耗。

---

### 5. 界面与交互设计 (High-Contrast Style)

UI 采用高对比度深色模式，针对跑步时的身体晃动，点击区域做了加宽处理。

#### 5.1 视觉布局图示

Android 主界面（环形步频仪表、步数/统计入口、BPM 微调等）见 `doc/cadenceStats.md` §2.1；iOS 尚未接入步频，仍为 BPM 主界面。

#### 5.2 交互逻辑细节

触觉反馈 (Haptics)：在点击 BPM 调节按钮时，Android 调用 View.performHapticFeedback，iOS 调用 UIImpactFeedbackGenerator，给跑者确认感。

常亮模式：运行期间请求 keepScreenOn，防止屏幕自动休眠。

锁定逻辑：开启锁定后，Android 禁用主界面 BPM 调节（含环心弹窗入口）、音量、增益、启停、重启，环形、步数、统计仍刷新；iOS 禁用主界面 BPM、启停、重启、音量/增益（无步频页）；双端设置抽屉（语言/主题/重音/音色/日志）不锁定。

---

### 6. Android 平台深度优化 (Anti-Kill & Low-Latency)

Android 系统的碎片化和严苛的后台管理是最大挑战。

* **流管理与降级**：
  * 首选 `AAUDIO_PERFORMANCE_MODE_LOW_LATENCY` + `AAUDIO_SHARING_MODE_EXCLUSIVE`。
  * **降级逻辑**：若独占模式失败（常见于蓝牙耳机或国产 ROM 限制），自动回退至 `AAUDIO_SHARING_MODE_SHARED` 模式。

* **XRun 监控**：累计记录采样溢出（Underrun/Overrun）用于观测；Buffer 尺寸固定为 2×burst。
* **保活三剑客**：
  1. **Foreground Service**：绑定常驻通知栏。
  2. **WakeLock**：防止 CPU 进入深度休眠。
  3. **Battery Optimization**：引导用户在系统设置中为 App 开启"不限制后台活动"。

---

### 7. iOS 平台深度优化 (System Integration)

* **Audio Session**：配置为 `AVAudioSessionCategoryPlayback`，支持后台持续发声。
* **RemoteIO**：直接控制 `AudioUnit` 回调，绕过高层 API 以获得极致稳定性。
* **锁屏集成**：对接 `MPRemoteCommandCenter`，支持在锁屏/耳机线控启停（暂不支持微调 BPM）。

---

### 8. 功能性模块设计

* **整点报时（PLANNED，未接线）**：
  * 规划使用系统级精确闹钟（Android `ExactAlarm` / iOS `UNNotification`）触发信号，并经 **SPSC Queue** 异步推送到音频线程；系统调度与队列均尚未实现。
  * 当前 core 仅以 `pendingChimeTriggers_` 原子计数触发（待接线）。

* **音频路由监测**：
  * 实时监听蓝牙耳机插拔。
  * 处理 `Sample Rate` 变更（如从 48kHz 切换到蓝牙 44.1kHz），自动重建相位增量系数。

---

### 9. 关键性能指标预测

| 指标 | 目标要求 | 实现手段 |
| --- | --- | --- |
| **算法层漂移** | 0 采样/小时（无累积量化误差） | 相位累加器（Double Precision） |
| **绝对时间精度** | 仅受硬件晶振限制（典型 ~20 ppm，月误差秒级） | 跟随音频时钟，跑步场景完全可接受 |
| **BPM 范围** | 120 - 220；Android 支持 0.1 精度（滑块），iOS 当前整数步进（±1/±5）并取整显示 | 逐采样计算逻辑 |
| **CPU 负载** | < 1% | NDK 原生运算 |
| **后台稳定性** | 连续运行 4h+ 不中断 | 核心服务常驻 + 电源白名单 |

---

### 10. 项目代码结构（实际）

```text
/cpp
  ├── CMakeLists.txt
  ├── aaudio_engine.cpp          // AudioEngine JNI 桥接 + AAudio 驱动
  ├── cadence_jni.cpp            // 步频 JNI 桥接
  ├── log_jni.cpp                // Logx JNI 桥接
  ├── gen_wav.cpp                // WAV 资源离线生成工具
  ├── tools/cadence_replay.cpp   // 解析 runbeat.log 中 cadence_raw 行的 host 回放工具
  ├── third_party/spdlog         // 日志库（v1.17.0，header-only）
  ├── core/                      // AudioEngine、CadenceDetector、Clock、Constants、Limiter、Log、SamplePlayer、WavLoader（.hpp，C++ Shared）
  └── test/                      // 8 个 C++ 测试（*.cpp）
/android/app/src/main
  ├── java/com/runbeat/audio/    // AudioEngine.java、CadenceNative.java、Logx.java
  ├── java/com/runbeat/pro/      // MainActivity、MetronomeService、PreferencesManager、AudioEngineRestorer、
  │                              // CadenceSensor、CadenceRawRecorder、CallStateMonitor、CadenceDisplay、CadenceRingView、CadenceChartView、CadenceStatsDialog
  └── assets/
        ├── chime.wav            // 位于 assets 根目录
        ├── sounds/default/      // tick_hi.wav、tick_lo.wav
        └── sounds/audios/       // 音色包 *.wav
/ios
  ├── project.yml                // XcodeGen 工程配置（WAV 直接引用 Android assets/sounds）
  └── RunBeatPro
        ├── App/                 // SwiftUI 入口、AudioSession 配置
        ├── Bridge/              // AudioEngineBridge.h/.mm（Obj-C++、共享 C++ Core、RemoteIO）
        ├── Model/AppState.swift // 应用状态与音频控制（偏好/日志开关等状态在 AppState / AudioEngineBridge，不在 Service）
        ├── Service/             // HapticManager.swift、RemoteCommandManager.swift
        ├── View/                // SwiftUI 界面组件
        ├── en.lproj/            // 英文本地化字符串（Localizable.strings）
        ├── zh.lproj/            // 中文本地化字符串（Localizable.strings）
        └── Info.plist
```

---

### 11. 日志系统

统一门面：一套级别、一套格式、一套 sink，C++ / Android / iOS 共用。实现为 `cpp/core/Log.hpp`（header-only），底座是 vendored 的 spdlog v1.17.0。

#### 11.1 分层

| 层 | 入口 | 说明 |
| --- | --- | --- |
| C++ | `beat::log::Get("RunBeat-Native")->info(...)` | 直连 spdlog logger |
| Android | `Logx.i("RunBeat-XRun", ...)` | native 可用时经 JNI 转发，否则回落 `android.util.Log` |
| iOS | `AudioEngineBridge.logInfo("AudioSession", message: ...)` | 同一 `beat::log::Get()`，ObjC 与 Swift 共用 |

除 `RunBeat-Beat` 外都是同步 logger：日志量小、不碰音频线程，因此不留异步队列，开关即时生效。

#### 11.2 级别与 tag

* 级别：`trace/debug/info/warn/error/critical`，全局默认 `trace`，release 同样保留。门面入口：C++ 直连 `->trace/debug/info/warn/error/critical`；Android 为 `Logx.t/d/i/w/e`（`critical` 只有常量与 native 通道，无封装方法）；iOS 为 `logInfo/logWarn/logError`。
* 级别口径：`error` 给「功能不可用」（Android 样本加载失败、流 / AudioUnit 创建失败）；`warn` 给「降级但仍可用」（iOS 样本加载失败保留原音色/强拍、流断开待重建、EXCLUSIVE 回落 SHARED、会话被重置、启动/恢复失败后可重试）；`info` 给状态迁移与周期性观测（`RunBeat-Stats`、`RunBeat-XRun`、步频传感器/进程边界、跟踪边界与会话小结）；`trace` 给高频数值（每拍、`nativeSetBpm`）；`debug` 给 1 Hz 级采样行（步频汇总）与约 5 次/秒的原始加速度分块行（`cadence_raw`）。
* tag 沿用原 logcat 标签：`RunBeat-Native`、`RunBeat-Beat`、`RunBeat-Stats`、`RunBeat-XRun`、`RunBeat-Service`、`RunBeat-Cadence`、`RunBeat-UI`、`AudioEngineBridge`、`AudioUnit`、`AudioSession`、`RemoteCommand`。
* `AudioEngine` 不是门面 tag：只用于 `librunbeat.so` 加载失败时的 `android.util.Log` 兜底。
* 步频链路走 `RunBeat-Cadence`：`info` 记传感器起停（`sensor started/stopped`）、新 Service/CadenceSensor 实例首次 start 的边界 `sensor session start requestedHz=200`（只重置采样率校准与流窗口并 `SetSampleRate(200)`，不重置累计统计/历史）、首个合法窗口完成的首次采样率校准（`rate calibrated requested=… actual=…`）、原始采集起停（`raw capture started/stopped file=runbeat.log samples=… bytes=…`）、`tracking acquired/lost`、会话小结（`session avg/max/acc/steps/sec`）；`RunBeat-Native` 的 `info` 记新进程首次初始化 native 引擎（`nativeInit`，对应全新 `gDetector`）；`warn` 记首次与后续窗口超出 50–2000 Hz（`rate ignored out of range actual=…`，不更新校准基准，首次校准前保持未校准）以及校准完成后运行中实测采样率偏离当前生效校准基准超过 2% 触发的带通重算（`rate rebalanced calibrated=… actual=…`）；`error` 记传感器缺失或注册失败；`debug` 记 1 Hz 汇总行（跟踪中 1 s、空闲 5 s，带 `cadence/avg/max/acc/steps/env/tracking/requestedHz/actualHz/trackedSteps`）与原始加速度分块行 `cadence_raw`（约 2 KB/块，约 5 次/秒）。会话小结在 START / RESTART / 各完全停止入口时各一条，只有步数大于 0 才写。
* 用户操作统一走 `RunBeat-UI`：一次操作一条 `info`（双端共用：`start/pause/resume/restart`、`bpm`、`volume`、`gain`、`accent`、`timbre`、`theme`、`language`、`lock`/`unlock`/`auto-lock`、`file log on/off`；Android 额外：`stop`、`stats`、权限结果），设置类用「值 + 名称」，失败分支走 `warn`。连续输入（BPM 长按、音量滑块）只在停手且值真的变化时记一条，不逐帧打点。

#### 11.3 sink

| 平台 | 系统日志 | 文件 |
| --- | --- | --- |
| Android | `android_sink`（tag = logger 名，只送原始 message） | `<filesDir>/logs/runbeat.log` |
| iOS | 自绘 `os_log` sink（subsystem `com.runbeat.pro`，category = logger 名） | `Library/Caches/Logs/runbeat.log` |
| host 测试 | Linux null sink；macOS OsLogSink | 仅 log_test 在临时目录落盘验证，其余不写 |

iOS 级别映射：`trace/debug → OS_LOG_TYPE_DEBUG`，`info/warn → OS_LOG_TYPE_DEFAULT`（`info` 用 DEFAULT 是为了让 `log show` 事后可查），`err → ERROR`，`critical → FAULT`。

文件 sink 使用 spdlog 原生 `rotating_file_sink_mt`，单文件上限 50 MiB，`max_files=1` 即保留 `runbeat.log` + `runbeat.1.log` 两个文件（含当前文件），总上限 100 MiB；3 秒周期 flush；目录不可写时自动降级为只打系统日志。原始采集数据以纯文本 `cadence_raw ts,x,y,z;...` 行写入同一组日志文件（见 `doc/cadenceDiagnosis.md` 任务 A），按 232 Hz 估算约 33–37 MB/h，加文本日志后总保留约 2.7 小时。

文件 sink 挂在 spdlog 自带的 `dist_sink` 上：面板「日志写入文件」开关就是挂载/摘除子 sink。关闭后不再写入、也不新建文件（句柄保留到 `Shutdown`）；`Shutdown` 之后再打开开关不会重开文件，只有下一次 `Init` 才会按新目录建。打开时立即创建文件，所以「开着但还没写」会看到一个 0 字节的 `runbeat.log`。状态存 Android `SharedPreferences` 的 `log_to_file` / iOS `UserDefaults` 同名键，默认开启。

#### 11.4 回调线程内的每拍打点

当前每拍打点仅 Android 接线（`SetTickCallback` 生产代码仅 `cpp/aaudio_engine.cpp` 调用，另有 `cpp/test/engine_test.cpp` 测试调用；iOS 未注册每拍回调）；iOS 当前 realtime 路径只入队（`BeatQueueSink`，无 direct os_log），由 drain 线程写。本节的 Android logd / 双 sink / 250B 等细节是 Android 路径。

`RunBeat-Beat` 是全链路唯一跑在音频回调里的日志，用途是核对「目标 BPM 是否精确打点」：逐拍记录 `beatSeq`、绝对帧位置与采样率，事后离线比对漂移。它是量测工具，不是业务日志，因此**刻意**留在回调线程内，中途不经过任何会阻塞的队列。

约束被单独收紧：

* 同步 logger + 两个 sink（logcat + 入队）+ `null_mutex`，正常路径不取锁；`Init` 时缓存裸指针，不做 registry 查找。
* `SPDLOG_ANDROID_RETRIES=0`，`EAGAIN` 不重试也不 sleep 等待 logd。
* 单独装了空的 error handler：logd 写失败直接丢弃，不退到默认 handler 的静态锁 + `localtime` + `fprintf`。
* 落盘不走 `gate`：格式化后的行写入 256 槽的单生产者环形队列（静态内存、无分配、无锁，满即丢），由 `Init` 起的 drain 线程每 100 ms 抽干后经 `gate` 写文件；文件开关同样生效。队列满时把丢弃计数以 `warning` 同时写进系统日志和文件，缺口在两条通道上都可见。
* 记录时间取回调侧的 `msg.time`，文件行的时间戳即打点时刻，落盘延迟不影响漂移分析；与其它 tag 的行序可能有 ≤100 ms 的错位。
* `memory_buf_t` 为 250 字节栈内缓冲，该行（约 30 字符）正常路径不产生堆分配。
* 剩余开销即一次 logd 写（含 `android_sink` 内部一次 250B 栈缓冲拷贝）+ 一次入队拷贝，180 BPM 下每秒 3 次，相对 buffer 周期可忽略。

这条链路的准入条件只有一条：观测打点本身。任何业务日志一律不得借道进入音频回调。
