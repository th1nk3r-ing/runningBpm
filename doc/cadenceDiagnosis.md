# 步频算法真机诊断报告

## 1. 背景

用户在真机（Android，型号 `25102RKBEC` / product `myron`）上跟随节拍器跑步，实际按 173/174 BPM 的节拍跑了一小时多，但应用估算步频长期在 200+，经常顶到 260 上限，且跟踪状态频繁切换。

- 有效会话：2026-12-28 18:36:02 → 19:55:49，约 79.6 分钟
- 目标 BPM：启动时 173，18:36:13 调为 174
- 日志拉取方式：`adb exec-out run-as com.runbeat.pro cat files/logs/runbeat.log`
- 日志文件：`doc/logs/runbeat-20261228.log`（3.37 MiB / 3,528,610 字节 / 46,023 行）
- 日志实际覆盖：2026-12-28 00:15:49 → 2026-12-29 01:09:52，含之前一次短会话（00:15–00:25）以及 19:55 暂停后仅 `RunBeat-XRun` 的持续记录

典型日志片段（19:55:40 附近，目标 174）：

```text
[2026-12-28 19:55:40.105] [debug] [RunBeat-Cadence] cadence=260.0 avg=220.8 max=297.6 acc=0.05 steps=24344 env=2.04 tracking=1 requestedHz=200 actualHz=232
[2026-12-28 19:55:48.455] [info] [RunBeat-UI] unlock
[2026-12-28 19:55:49.467] [info] [RunBeat-UI] pause
[2026-12-28 19:55:49.470] [info] [RunBeat-Native] nativePause
```

## 2. 日志概况

| 项 | 数值 |
| --- | --- |
| 文件大小 | 3.37 MiB（3,528,610 字节） |
| 总行数 | 46,023 行，平均 76.7 字节/行 |
| 跑动期间（18:36–19:55，80 个分钟桶） | 约 2.39 MiB，平均 **30.6 KB/分钟**（约 348 行/分钟），折合约 1.8 MB/小时 |
| 暂停后（19:56–01:09） | 平均 **3.1 KB/分钟**（约 57 行/分钟，主要是每秒一条 `RunBeat-XRun`） |
| 文件轮转配置（改动前） | 单文件 4 MiB、`max_files=2`（共 3 个文件），约可保留 6.7 小时跑动日志 |

按 level 统计：`info` 28,215 行、`trace` 13,946 行、`debug` 3,862 行；没有 `warn` / `error` / `critical`。

按 tag 统计：`RunBeat-XRun` 22,839、`RunBeat-Beat` 13,942、`RunBeat-Stats` 4,790、`RunBeat-Cadence` 4,397、`RunBeat-Native` 41、`RunBeat-UI` 14。

有效会话内 `RunBeat-Cadence` debug 汇总共 3,736 条 `tracking=1` 采样：

| 指标 | 数值 |
| --- | --- |
| 显示步频中位数 | 191.9 SPM（均值 213.3） |
| 显示步频 p75 / p95 | 260.0 / 260.0 |
| 顶到显示上限 260 的采样占比 | 27.7%（1032/3725） |
| 内部 `avgSpm` | 220.9 |
| 内部 `maxSpm` | 297.6 |
| `acc` | 0.05 |
| 结束计步 | 24,389 步（19:55:48）；按 174 步/分 × 79.6 分钟应约 13,800 步，约 **1.76 倍** |
| 跟踪切换 | `tracking acquired` 263 次 / `tracking lost` 262 次 |
| 实际采样率 | 全程 232 Hz（请求 200 Hz，校准日志 231.9 Hz） |

## 3. 节拍/声音输出精度（结论：精准，不是本次问题源）

分析了 `Clock`、`AudioEngine`、`aaudio_engine.cpp` 以及日志中的 `RunBeat-Beat` / `RunBeat-Stats` / `RunBeat-XRun`：

- 有效会话共 13,883 拍，beat 序号连续，无丢拍、无 dropped；全程 `sr=48000`，无流重建、无错误日志。
- 173 BPM 理论间隔 `48000*60/173 = 16647.3988` 帧，日志仅出现 `16647×19`、`16648×13`；174 BPM 理论间隔 `16551.7241` 帧，日志仅出现 `16551×3821`、`16552×10028`。
- 174 BPM 段 13,849 个间隔累计：实际 229,224,827 帧，理论 229,224,827.586 帧，残差 -0.586 帧（**-12.2 µs / 79.6 分钟**），无累积漂移。
- 声音在回调内命中的当帧 `out[i]` 立即混入，不是按 burst=192 帧（4 ms）边界对齐，不存在 4 ms 量化抖动；`xruns=0` 共 4,802 条。
- 每拍日志时间戳存在 -2.8 ms ~ +5.2 ms（std 1.63 ms）的回调线程唤醒/打日志抖动；真正决定节拍位置的是 `frame` 轴，该轴无抖动。
- 173→174 切换相位连续；pause→resume 相位保留正确。

无法从现有日志确认：`xruns=0` 只代表 AAudio API 计数为 0，不能证明 SHARED 混音器/HAL 层绝对无丢帧；Beat 日志时间戳不是 DAC 出声时刻，端到端固定延迟未测量。8ms 缓冲余量仍需新观测日志和真机数据评估。

## 4. 剩余问题与待确认项

### 需要原始波形确认（任务 A）

1. 当时约 5 次/秒的额外触发到底来自脚跟/蹬地二次峰、手臂/躯干晃动、带通余振还是传感器噪声——现有日志没有 x/y/z、滤波后包络、触发时间戳和间隔分支明细。
2. 算法修复后的参数（最小间隔 0.22s、资格累计 5s 且 ≥8 个间隔、中位窗口 7）在真实波形和 174 SPM 场景下的效果，需要离线回放与真机复跑确认。
3. 5s 资格窗口的候选值（4/5/6s）尚未用真机数据回放对比；若 4s 回放稳定且延迟收益明显，可考虑下调，不建议低于 4s。
4. 200Hz 请求 / 232Hz 实际失配在真实波形上的影响以及 2% 校准阈值的实际效果，仍需真机采集验证。
5. 用户真实步频目前仅来自用户描述和节拍日志（174 BPM），缺少独立足部真值标注。

### 统计口径（次要）

- `steps_` 会累计被接受但判为离群的步点，而 `avgSpm` / `activeSec` 只在 tracking 且有效步新鲜时累计；两者仍不必然满足 `steps ≈ avg×activeSec/60`。若需要严格互相校验，需另行统一口径。

### 测试与平台覆盖

- 尚无 200/232Hz 失配与 `CadenceSensor.trackSampleRate` 2% 阈值分支的自动化测试。
- 合成信号仍偏干净：没有真机三轴姿态、脚跟着地/蹬地双峰、左右不对称等真实波形；需要原始数据回放测试。
- iOS 未接步频；仅有语法检查，无真机日志验证。
- 真机复跑 173/174 BPM 场景并对比新旧 `RunBeat-Cadence` 日志仍待完成。

## 5. 待办任务

### 任务 A：补齐传感器原始数据采集（已实现，待在任务 C 真机验证）

目标：下次真机运行能拿到可离线回放的原始三轴加速度流，直接写入 `runbeat.log` 日志轮转体系，不影响音频回调。

已实现设计：

- 数据格式：纯文本日志行，消息为 `cadence_raw <ts>,<x>,<y>,<z>;<ts>,<x>,<y>,<z>;...`，其中 `ts` 为 `SensorEvent.timestamp`（纳秒），`x/y/z` 用 `Locale.US`、`%.4f` 格式化。
- 写入位置：直接走现有 `Logx.d("RunBeat-Cadence", ...)` 写入 `files/logs/runbeat.log`，不另建文件、不引入二进制数据，`grep cadence_raw runbeat.log` 即可查看。
- 轮转：日志使用 spdlog 原生轮转，单文件上限 50 MiB，`max_files=1` 即保留 `runbeat.log` + `runbeat.1.log` 两个文件，总上限 100 MiB。
- 控制：跟随「日志写入文件」开关（`log_to_file`），关闭时停止写入，运行中切换即时生效（关闭前先写出停止日志）；仅传感器运行时采集。
- 缓冲：`CadenceRawRecorder` 在 `onSensorChanged`（传感器 HandlerThread）中按文本拼接样本，累计达到 2048 字符（约 2 KB，按每样本约 41–47 字符约 44–50 条）调用一次 `Logx.d`，避免逐样本打日志和 logcat 单条 4 KB 截断；`CadenceSensor.stop()` / `setRawCaptureEnabled(false)` 可能由主线程调用 `close()` 写出尾部缓冲，`close()` 与传感器回调通过 `callbackLock` 串行化；不触碰音频回调。
- 开销：每样本约 41–47 字节，232 Hz ≈ 33–37 MB/小时，加普通文本日志后约 35–39 MB/小时；单文件约 1.3–1.4 小时，两份约 2.6–2.8 小时。
- 日志：采集开始/结束各一条 `RunBeat-Cadence` info（`file=runbeat.log`、样本数、字节数）；新 Service/CadenceSensor 实例首次 `start()` 输出 `sensor session start requestedHz=200`（每实例仅一次；设备/回放只重置采样率校准与流窗口并 `SetSampleRate(200)`，不重置累计统计/历史，Service 重建保留恢复态），每次起停仍记 `sensor started requestedHz=200` / `sensor stopped`；新进程首次初始化 native 引擎输出 `[RunBeat-Native] nativeInit`，对应全新的步频检测器 `gDetector`。
- 离线工具：host 目标 `cadence_replay`（`cpp/tools/cadence_replay.cpp`），用法 `cadence_replay <runbeat.log> [--target <spm>]`；逐行解析 `cadence_raw` 文本行，忽略普通日志行，按原时间戳送入 `CadenceDetector`，并识别两级别边界：`sensor session start requestedHz=200`（新 Service/CadenceSensor 实例首次 start）只重置采样率校准与流窗口并 `SetSampleRate(200)`，不重置累计统计/历史（对应 Service 重建保留恢复态）；`[RunBeat-Native] nativeInit`（新进程首次初始化 native 引擎）为进程边界，执行完整 detector reset、`SetSampleRate(200)` 及采样率校准/流窗口重置（对应设备新进程 `gDetector` 全新）。另识别 `sensor started/stopped` 与 `session avg=` 边界以对齐设备采样率校准和会话统计。采样率校准按 2% 阈值与窗口规则复现：首个窗口实测超出 50–2000 Hz 时只记 `rate ignored out of range actual=…` 并保持未校准，之后首个合法窗口才输出 `rate calibrated requested=… actual=…` 并完成首次校准；校准完成后偏离超过 2% 才输出 `rate rebalanced calibrated=… actual=…`；校准窗口内相邻采样间隔超过约 3 倍标称周期（gap）时丢弃当前窗口、不触发重校准，以当前样本重新起窗。未显式传 `--target` 时从 `[RunBeat-UI] ... bpm=` 行同步目标（无匹配回退 180），显式传参则全程固定。输出复现采样率校准、`tracking`、1s/5s 汇总（含 `trackedSteps`）和 `session` 的**消息字段与行为**（裸消息行，不含时间/级别/tag 前缀）。采样率校准与校准窗口 gap 规则在 `cadence_replay.cpp` 中独立复刻，修改这些规则需同步修改回放工具并重新编译；其它算法参数或分支修改 `CadenceDetector.hpp` 后重新编译即可。

### 任务 C：真机回归与验证

- 用本次真机原始波形回放验证：步数 ≈ 真实步数、内部 `maxSpm` 不越界、acquired/lost 次数大幅下降、显示稳定跟随 173/174，并对比 4/5/6s 资格窗口。
- 真机复跑 173/174 BPM 场景，对比 `RunBeat-Beat` frame 精度仍然无漂移，`RunBeat-Cadence` 日志与离线回放一致。
- 补充 200/232Hz 失配、采样率阈值分支与真实波形回放自动化测试。

## 6. 附件

- 完整真机日志：`doc/logs/runbeat-20261228.log`
- 拉取命令：

```bash
adb exec-out run-as com.runbeat.pro cat files/logs/runbeat.log > doc/logs/runbeat-20261228.log
```

- 关键复现/统计：有效会话 `2026-12-28 18:36:02`–`19:55:49`，目标 BPM 173→174；`RunBeat-Cadence` debug 汇总 1Hz，含 `cadence/avg/max/acc/steps/env/tracking/requestedHz/actualHz`。
