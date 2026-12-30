# 步频实时统计 — 设计方案

## 1. 目标

在节拍器（目标 BPM）之上提供实测步频：

- 实时步频（SPM），1 秒刷新，冷启动约 5 秒完成资格确认（累计 ≥5 s 且 ≥8 个有效接受间隔）。
- 与目标 BPM 的偏差。
- 本次跑步统计：平均、最高、跟拍率、有效时长、总步数、近 60 秒趋势。
- 熄屏与切后台期间继续采集与累计。
- 算法核心位于 C++ 层，Android 与 iOS 共用同一实现。

分工：**C++ 只算，平台只搬，UI 只画。**

---

## 2. 界面

### 2.1 主页面

```text
┌──────────────────────────────────────────┐
│ ⚙             ● 运行中             🔒    │
├──────────────────────────────────────────┤
│                                          │
│               ╭────────────╮             │
│            ╭──╯            ╰──╮          │
│           ╱   SPM     176    ╲           │
│          │    目标    173.0   │          │
│           ╲            Δ -4  ╱           │
│            ╰──╮        ╭───╯             │
│               ╰────────╯                 │
│                                          │
├──────────────────────────────────────────┤
│              00:32:18              ↻      │
├──────────────────────────────────────────┤
│   1,284 步                       统计 ›  │
├──────────────────────────────────────────┤
│   [ -5 ]   [ -1 ]   [ +1 ]   [ +5 ]      │
│   ┌────────────────────────────────────┐ │
│   │              PAUSE                 │ │
│   └────────────────────────────────────┘ │
├──────────────────────────────────────────┤
│   音量 ▬▬▬▬▬▬▬▬▬▬               x1       │
└──────────────────────────────────────────┘
```

页面自上而下：状态条、环形仪表、计时行、步数 + 统计入口、BPM 微调、启停、音量与倍率。语言、主题色、音色、重音、写日志位于侧滑抽屉。

**环形仪表**

- 圆环范围映射 **150–210 SPM**，目标位置以三角刻度标出；跟踪中按实测值填充。目标 BPM 越界时刻度夹在环的两端。
- 环心为两行「标签 + 数值」：`SPM` / `目标` 为 12sp 小字、右对齐在 52dp 标签列；数值在 100dp 定宽列内水平居中。
- 定宽列的目的：数值中心恒定落在环心（`52 + 10 + 100 + 62 = 224dp`，右侧 62dp 留白与左侧标签列等宽），切状态、换数值宽度都不漂移。第一行高度固定 76dp，`–` 占位时不改变块高。
- 实测步频 62sp（主题色）、目标 38sp（主题色降饱和派生）、状态/偏差 15sp。
- 目标色规则：保留主题色相，饱和度 ×0.62、明度 ×0.96；无色相（白月）退回 `#8E8E93`。环上目标刻度同色，二者成组。
- 数值块整体可点，打开 0.1 精度 BPM 滑块；锁定态禁用。
- 偏差配色：`|Δ| ≤ 3` 主题色，`≤ 6` `#FFC107`，`> 6` `#F44336`；偏差按取整后的整数判定，与显示文本一致。
- 目标变化时数值缩放 `1.0 → 1.10 → 1.0`（180ms），环上刻度 200ms 滑动到新角度；连发节流 200ms。

**状态**

| 状态 | 第 1 行 | 第 2 行 | 第 3 行 |
| --- | --- | --- | --- |
| 停止 | `BPM 173` 62sp 主题色（带小数时 40sp 显示 `173.5`） | 隐藏 | `开始后显示实测步频` |
| 运行中，无步伐信号 | `SPM –` 40sp 次要灰 | `目标 173.0` 派生色 | `等待步伐` |
| 运行中，跟踪中 | `SPM 176` 62sp 主题色 | `目标 173.0` 派生色 | `Δ -4` 偏差色 |
| 暂停 | `SPM 176` 62sp 次要灰 | `目标 173.0` 次要灰 | `已暂停` |

完全停止（长按启停按钮）归零回到第一行状态。锁定时环形仪表与统计照常刷新，仅禁用调节类控件。

### 2.2 统计面板

点击 `统计 ›` 打开底部抽屉 `Dialog`：`Window` 底部对齐、宽度撑满、顶部圆角，无额外依赖。

```text
┌──────────────────────────────────────────┐
│                  ▁▁▁▁                    │
│  本次跑步                            ✕   │
│                                          │
│  ┌────────┬────────┬────────┬─────────┐  │
│  │ 平均178 │ 最高181 │ 跟拍 92%│ 32:18  │  │
│  └────────┴────────┴────────┴─────────┘  │
│                                          │
│  步频趋势（近 60s）          目标 180 ─  │
│  190┤        ╭╮                          │
│  180┼────────╯╰──────╮    ╭╮  ─ ─ ─ ─   │
│  170┤                ╰────╯╰──╯          │
│     └──────────────────────────────      │
│                                          │
│  步数 1,284            当前偏差 -4 SPM   │
└──────────────────────────────────────────┘
```

- 打开期间 1 秒刷新，关闭不影响后台累计。
- 曲线取 native 的 60 点环形缓冲，重开面板保留历史。
- 曲线纵轴以 150–210 SPM 为基准：`[min(150, 有效值, 目标) − 5, max(210, 有效值, 目标) + 5]`，无数据时显示空态。
- 跟拍率在 `accuracyValid == 0` 时显示 `—`；当前偏差仅在 `tracking` 且未暂停时显示，否则显示 `—`，文本与配色按取整后的整数判定。
- 暂停时停止采样，主界面读数、目标数值与状态文字变灰，环形进度改用次要灰（读数取暂停前最后一次有效值）；统计面板数值冻结在暂停前快照、当前偏差显示 `—`，曲线停止追加。恢复后首个样本与暂停前末样本间隔 >100 ms，按 gap 清除 episode，tracking 与读数清空，需重新累计约 5 s 且 ≥8 个有效接受间隔完成资格确认后才恢复跟踪与主题色；累计步数、有效时长、最高步频、跟拍率、跟踪期步数与曲线历史保留并继续累计。
- 完全停止后统计归零，面板为空态（平均值/最高/跟拍率/偏差显示 `—`，有效时长 `00:00:00`，步数 0，曲线显示暂无数据）。

### 2.3 数值格式

| 项 | 格式 |
| --- | --- |
| 目标 BPM | `%.1f` |
| 实时/平均/最高步频 | 整数 |
| 偏差 | 带符号整数，`+3` / `-4` |
| 跟拍率 | 整数百分比 |
| 步数 | 千分位 |
| 有效时长 | `HH:MM:SS` |

---

## 3. C++ 算法层

### 3.0 跑步运动模型

运动学关系：`v = c·L/60`，步周期 `T = 60/c = t_c + t_f`（触地 + 腾空）。步频由步周期决定，与步长解耦，因此变速时步频的变化幅度远小于速度。

生理区间：

| 状态 | 步频 SPM | 步长 m | 速度 m/s |
| --- | --- | --- | --- |
| 走 | 90–130 | 0.6–0.8 | 0.9–1.7 |
| 慢跑 | 140–165 | 0.9–1.2 | 2.1–3.3 |
| 常规跑 | 160–185 | 1.1–1.5 | 2.9–4.6 |
| 快跑 | 185–205 | 1.3–1.8 | 4.0–6.2 |
| 冲刺 | 200–260 | 1.6–2.2 | 5.3–9.5 |

变化率上限：

| 过程 | 典型 | 物理上限 |
| --- | --- | --- |
| 走→跑切换 | 110→165 / 5s ≈ 11 SPM/s | 15 SPM/s |
| 冲刺加速 | 180→240 / 3.5s ≈ 17 SPM/s | 20 SPM/s |
| 匀速自然漂移 | < 1 SPM/s | 2 SPM/s |
| 主动减速 | 180→150 / 4s ≈ 7.5 SPM/s | 10 SPM/s |
| 停止 | 170→0 / 2.5s ≈ 68 SPM/s | 由无步点超时处理 |

单步变化量 `Δc = (dc/dt)·(60/c)`：150 SPM 时 8.0（5.3%），180 时 6.7（3.7%），210 时 5.7（2.7%）。

观测模型：

- 生理步间隔变异 `σ_ε ≈ 2%–4%`，叠加插值误差约 0.5%，合计约 3%（180 SPM 时 ±5.4 SPM）。
- 粗差：漏检一步 `T≈2T̄`（−50%），单步双触发 `T≈0.5T̄`（+100%），摆臂误触发 `T≈0.7T̄`（+43%）。

生理变化 ≤ 5%、噪声 ≤ 6%、粗差 ≥ 43%，三者之间留有约 7 倍间隔，因此入窗门限取 **±12%**。

步频过程用 OU 描述自然波动：`dc = θ(μ−c)dt + σ dW`，`θ ≈ 0.15/s`、`σ ≈ 2.5 SPM/√s`，稳态 `σ_c ≈ 4.6 SPM`；意图变速叠加为有界斜坡 `|u| ≤ 20 SPM/s`（加速）或 `40 SPM/s`（减速）。

### 3.1 文件与接口

| 文件 | 内容 |
| --- | --- |
| `cpp/core/CadenceDetector.hpp` | header-only，检测、统计、曲线缓冲 |
| `cpp/cadence_jni.cpp` | JNI 桥接 |
| `cpp/test/cadence_detector_test.cpp` | 合成信号单测 |
| `cpp/CMakeLists.txt` | `runbeat` 增加 `cadence_jni.cpp`；`RUNBEAT_TESTS` 增加 `cadence_detector_test` |

```cpp
namespace cadence {

struct Snapshot {
    double cadenceSpm;       // 0 = 未跟踪
    double avgSpm;           // activeSec < 0.5 s 时为 0
    double maxSpm;
    double accuracy;         // 0..1；accuracySec < 0.5 时为 0
    double activeSec;
    double targetSpm;
    long long steps;         // 全部确认步点
    long long trackedSteps;  // tracking 期间接受的步点，跨 episode 保留
    bool tracking;
    double envelope;         // 当前包络，仅用于真机标定日志
    bool accuracyValid;      // accuracySec >= 0.5，accuracy 可显示
};

class CadenceDetector {
public:
    static constexpr int kHistorySize = 60;

    void Reset() noexcept;
    void SetTarget(double spm) noexcept;
    void SetSampleRate(double hz) noexcept;   // 合法范围 50–2000 Hz；立即清除 episode，下一有效样本重同步并跳过判步
    bool Push(float x, float y, float z, std::int64_t tsNanos) noexcept;   // 返回 push 后 tracking
    Snapshot GetSnapshot() const noexcept;
    // 写入旧→新，前部不足补 0；0.0 = 该秒无数据；返回实际有效点数 min(capacity, available)
    int CopyHistory(float* out, int capacity) const noexcept;
};

} // namespace cadence
```

### 3.2 处理流程

1. 合成幅值 `m = √(x² + y² + z²)`，与手机朝向无关。
2. 输入有效性与连续性：首个有效样本、`SetSampleRate` 变更后、gap 恢复（相邻样本间隔 > 100 ms）以及非有限样本后的首个有效样本，按当前幅值 Prime 两级滤波器（带通稳态输出为 0）并跳过该样本判步。gap 与非有限样本立即清除 episode，且不累计统计、不推进显示斜率与曲线（历史冻结，恢复后追加）；`SetSampleRate` 变更时也立即清除 episode。非有限样本仍推进 2.5 s 超时并发布快照。
3. **两级级联**带通（4 阶）保留 5–25 Hz：每级 RBJ 二阶，`fc = 11.2 Hz`、`Q = 0.56`。手臂摆动（约 1.5 Hz）衰减约 −35 dB，有效通带约 6.5–19 Hz。
4. 整流后取快包络 `E = EMA(|bp|, τ = 0.1s)`。
5. 动态阈值：`|bp|` 上穿 `max(0.55E, 0.6 m/s²)` 判定进入峰值区，回落至 `max(0.25E, 0.2 m/s²)` 重新武装；每次上穿触发后 100 ms 内不重新武装（含因间隔过短被丢弃的触发），被丢弃触发的 blank 截止为 `min(step + 100 ms, lastStep + minInterval)`（`minInterval = 220 ms`），避免高步频下越过下一真实步。
6. 步点时刻取上穿阈值的线性插值位置，消除采样量化误差。
7. 步间隔：短于 220 ms 的触发直接丢弃（不计步、不更新步点/有效步点、不重置离群计数、不入窗）；220–1500 ms 计步、刷新有效步点并进入间隔处理；超过 1500 ms 的长间隔计步并立即清除 episode（间隔窗口、平滑、显示、跟踪状态与资格），重新捕获需重新累计 ≥5 s 且 ≥8 个有效接受间隔。gap、非有限样本与 `SetSampleRate` 变更立即清除 episode（无需等待 2.5 s 超时）；连续 2.5 s 无有效步点同样清除 episode。gap、非有限样本、超时、采样率变更、重同步、长间隔及接受间隔都会清零离群计数。
8. 抗污染：`|60/dt − ĉ| > 12%·ĉ` 判为粗差，计入步数但不入窗、不计 `trackedSteps`；连续 4 次粗差立即清除 episode（间隔窗口、平滑、显示、跟踪状态与资格）并重新完成资格确认，不再以中位数重置窗口或保留原资格。
9. 步频：`median(最近 7 个间隔)`（不足 7 个用全部）→ `60 / median` → EMA(`α=0.35`)，限制在 90–260 SPM；满 3 个有效接受间隔后仅产生内部首个估计，显示与跟踪资格需累计有效接受间隔 ≥5 s 且 ≥8 个。
10. 显示：变化率限制为加速 20 SPM/s、减速 40 SPM/s；首次获得估计时直接对齐（人无法从 0 缓慢加速到跑步步频）。
11. 跟踪：连续 2.5 s 无有效步点清除 episode（间隔窗口、平滑、显示、跟踪状态与资格，步数与累计统计保留），重新捕获同样需累计 ≥5 s 且 ≥8 个有效接受间隔；gap、非有限样本、`SetSampleRate` 变更与连续 4 次离群也立即清除 episode 并重新确认资格。无独立的 8 s 清窗。

### 3.3 统计口径

| 指标 | 定义 |
| --- | --- |
| 步数 | 确认步点总数（含未入窗的离群间隔与长间隔，不含短于 220 ms 的被拒触发） |
| 跟踪期步数 | `trackedSteps`：仅 `tracking` 期间被接受入窗的步点；资格确认期、离群间隔与短间隔不计，跨 episode 保留，`Reset` 清零 |
| 有效时长 | 仅当 `tracking` 且距上一有效步点 ≤ 1.5 s 时按连续样本间隔 `dt` 累计；gap / 非有限 / 重同步分支不累计 |
| 平均步频 | `∫ĉ dt / 有效时长`（时间加权，积分与有效时长同条件累计）；`activeSec < 0.5 s` 时输出 `0`（界面显示 `—`） |
| 最高步频 | 进入跟踪 2 s 后（严格 >2 s）平滑值的最大值 |
| 跟拍率 | `accuracy = inTargetSec / accuracySec`；仅当 `tracking` 且距上一有效步点 ≤ 1.5 s 时累计：进入跟踪 2 s 后（严格 >2 s，即 settle 起计）才开始累计分母 `accuracySec`，分子仅累计其中 `|显示值 − 目标| ≤ 3` 的时长；起步收敛期不计入分子分母；`accuracySec < 0.5` 时 `accuracy = 0` 且 `accuracyValid = false` |
| 曲线 | 按连续采样时间累计 1 Hz 采样平滑步频，60 点环形缓冲；非跟踪秒写 `0.0`；暂停 / gap 期间冻结，不补 0 |

间隔离群处理：短于 0.22 s 的触发直接丢弃，不计步也不改动窗口、步点或离群计数；偏离当前平滑步频超过 12% 的间隔计入步数但不入窗、不计 `trackedSteps`；连续 4 次离群立即清除 episode 并重新资格确认（不再取中位数保留资格）。超过 1.50 s 的长间隔计步并清除 episode（窗口 / 平滑 / 显示 / 跟踪资格），gap / 非有限样本 / `SetSampleRate` 变更同样立即清除 episode；重新捕获需累计 ≥5 s 且 ≥8 个有效接受间隔。累计统计（步数、有效时长、积分、最高、跟拍率、`trackedSteps`）不随 episode 清除回退，仅 `Reset` 清零。`CopyHistory` 返回实际写入的有效点数 `min(capacity, available)`，前部补 0。

`SetTarget` 只影响后续跟拍率累计，历史数值不重算。

### 3.4 参数

| 参数 | 值 |
| --- | --- |
| 采样率 | 请求 200 Hz；native 合法范围 50–2000 Hz；按实测平均间隔校准滤波器（阈值 2%） |
| 带通 | 5–25 Hz，两级 RBJ 二阶级联，`fc 11.2 Hz`，`Q 0.56` |
| 包络 | `EMA(|bp|, τ=0.1s)` |
| 上穿 / 重武装 | `max(0.55E, 0.6 m/s²)` / `max(0.25E, 0.2 m/s²)` |
| 重新武装屏蔽 | 每次上穿触发后 100 ms（含被丢弃的短间隔触发）；被丢弃触发的 blank 截止为 `min(step + 100 ms, lastStep + minInterval)`，`minInterval = 220 ms` |
| 有效间隔 | 220–1500 ms；< 220 ms 触发丢弃（不计步、不清离群计数）；> 1500 ms 计步并清除 episode |
| 样本连续阈值 | 100 ms（超过视为 gap，清除 episode、重同步并跳过判步） |
| episode 清除 | 连续 2500 ms 无有效步点；gap / 非有限样本 / `SetSampleRate` 变更 / 连续 4 次离群立即清除；重新捕获需累计 ≥5 s 且 ≥8 个有效接受间隔 |
| 退出跟踪 | 2500 ms 无有效步点随 episode 清除；gap / 非有限 / 采样率变更 / 4 次离群立即退出 |
| 间隔窗口 | 中位数，最近 7 个 |
| 离群门限 | 偏离平滑步频 12% |
| 离群计数清零 | 超过 1.50 s 长间隔 / gap / 非有限 / 超时 / 采样率变更 / 重同步 / 接受间隔 / episode 清除 |
| 连续离群重置 | 4 次，清除 episode 并重新资格确认（累计 ≥5 s 且 ≥8 个有效接受间隔） |
| 平滑系数 | 0.35 |
| 显示斜率 | 加速 20 / 减速 40 SPM/s |
| 显示范围 | 90–260 SPM |
| 内部估计 / 跟踪资格 | 3 个有效接受间隔产生内部首个估计；累计 ≥5 s 且 ≥8 个有效接受间隔建立或恢复 `tracking` |
| settle 门槛 | 进入跟踪后 2 s（严格 >2 s），跟拍率与最高步频起计 |
| 跟拍率容差 | `|显示值 − 目标| ≤ 3 SPM` |
| 曲线 | 1 Hz × 60 点（按连续采样时间累计，暂停/gap 冻结不补 0） |

阈值与包络下限为首版取值，用真机 60 秒跑步日志标定后固化。采样率在启动后 1 秒内由实际平均间隔估计，首个样本只作窗口起点不计入计数；实测超出 50–2000 Hz 记 `rate ignored out of range actual=…` 并忽略、不更新基准，且不视为完成首次校准（保持未校准）；之后首个合法窗口才完成首次校准并记录 info `rate calibrated requested=… actual=…`，偏差超过 2% 时调用 `setSampleRate` 重算带通并更新基准。校准完成后的运行中后续窗口偏离当前基准超过 2% 且实测在 50–2000 Hz 内时记录 warn `rate rebalanced calibrated=… actual=…` 并重算更新基准；后续窗口超出范围仍记 `rate ignored out of range actual=…` 并忽略。校准状态跨 pause/resume 保留；基准是 native 当前实际生效的采样率（仅合法范围 50–2000 Hz 且真正调用 `setSampleRate` 后才更新）。校准窗口内若相邻采样间隔超过约 3 倍标称周期的 gap，丢弃当前窗口、以当前样本重新起窗，不触发本轮校准/重校准。

### 3.5 线程与性能

- `Push` 由传感器线程调用，检测状态单线程独占。
- `GetSnapshot` / `CopyHistory` 由 UI 线程调用，内部一把轻量 `std::mutex` 拷贝 POD。
- 不进入音频回调线程，`AudioEngine` 的实时安全约束不受影响。
- 每样本固定开销：两次 biquad、两次 EMA、若干比较；内存 O(1)。200 Hz 下每秒约 400 次乘加，可忽略。

---

## 4. Android 接入

### 4.1 采样

- `CadenceSensor`：`SensorManager` + 专用 `HandlerThread`，以 `samplingPeriodUs = 5000`（请求 200 Hz）注册 `TYPE_ACCELEROMETER`，回调中用 `SensorEvent.timestamp` 作为时间戳。新 Service/CadenceSensor 实例首次成功 `start()` 输出 info `sensor session start requestedHz=200`（每实例仅一次）；该边界只重置采样率校准与流窗口并 `SetSampleRate(200)`，不重置累计统计与历史，Service 重建时保留恢复态；离线回放据此只重置采样率校准与流窗口。新进程首次初始化 native 引擎时由 `[RunBeat-Native] nativeInit` 标记进程边界（`gDetector` 全新），回放在该边界执行完整 detector reset、`SetSampleRate(200)` 与采样率校准/流窗口重置。每次起停仍记录 `sensor started requestedHz=200` / `sensor stopped`。
- 启动后 1 秒内统计实际平均间隔，估算真实采样率；首个样本只作窗口起点不计入计数；校准窗口内相邻采样间隔超过约 3 倍标称周期的 gap 时丢弃当前窗口、以当前样本重新起窗，不触发本轮校准/重校准。实测超出 50–2000 Hz 记 `rate ignored out of range actual=…` 并忽略、不更新基准，且保持未校准；之后首个合法窗口才记 info `rate calibrated requested=… actual=…` 并完成首次校准（偏差超过 2% 时调用 `setSampleRate` 重算带通并更新基准）。校准完成后的运行中后续窗口相对当前生效基准偏差超过 2% 且实测在合法范围 50–2000 Hz 内时记 warn `rate rebalanced calibrated=… actual=…` 并重算更新基准；后续窗口超出范围仍记 `rate ignored out of range actual=…` 并忽略。校准状态跨 pause/resume 保留，基准为 native 当前实际生效采样率。
- `stop()` 先置 `running = false`、移除回调并等待在途回调结束，避免随后的 `reset` 被在途样本污染；传感器缺失或注册失败会锁存，只报一次 `error`，后续不再尝试启动。
- 不申请 `ACTIVITY_RECOGNITION`，不使用 `TYPE_STEP_DETECTOR`；原始加速度计无需运行时权限。
- 传感器不可用时 `CadenceSensor.isSupported() == false`（综合传感器存在性与 native 库可用性 `CadenceNative.isAvailable()`，勿混淆），运行中主页面环形区显示不支持提示，其余功能正常。

### 4.2 生命周期

采样由 `MetronomeService` 持有，随 `currentRunning && !currentPaused` 开关。Service 在 `onCreate`（含 sticky 进程重建恢复）和每次启动采样前（`syncPlaybackGuards`）同步当前目标 BPM 到 native。所有完全停止入口统一按「停采样 → 有步数时写一次会话小结 → reset」收尾；暂停停采样、不 reset、不写小结，累计统计与历史保留。

| 触发点 | 动作 |
| --- | --- |
| `START` | 先收尾旧会话（有步数写小结）并 reset；服务同步目标 BPM 后 `CadenceSensor.start()` |
| `RESUME` | `CadenceSensor.start()`，不 reset；累计统计与历史保留并继续累计。恢复首样本距暂停前末样本 >100 ms，按 gap 清 episode，tracking/读数清空，需重新累计约 5 s 且 ≥8 个有效接受间隔后才恢复跟踪与主题色 |
| `PAUSE` | 同步 `CadenceSensor.stop()` 停采样，不 reset、不写小结；累计统计与历史保留，保留最后一次读数用于变灰显示 |
| `RESTART` | 停采样、收尾旧会话（有步数写小结）并 reset，服务随后重新开始采样 |
| 长按停止 / `Back`（`stopPlayback`） | 停采样 → 写一次会话小结（步数 > 0）→ reset，清除残留读数；`stopExplicitly` 结束服务 |
| 通知栏停止 | `handleStopRequest`：停采样 → 写小结 → reset |
| 最近任务划掉 | 同通知栏停止（`onTaskRemoved` → `handleStopRequest`） |
| `stopExplicitly` / Service `onDestroy` | 活跃会话由调用方在 `stopExplicitly` 前通过 `finishCadenceSessionNow()` 收尾（无活跃会话的 `onDestroy` 分支无需收尾）；`onDestroy` 只停采样并清理状态，不再 reset，避免延迟销毁影响新会话；系统回收不 reset 以保留恢复态 |

`CadenceSensor.stop()` 先置 `running = false` 并清理回调，等待在途回调结束后再返回，防止随后的 `reset` 被在途样本污染。Activity 只读数据，销毁与重建不影响采样与统计。

### 4.3 桥接

`CadenceNative` 沿用 `AudioEngine` 的降级模式：静态块加载 `runbeat`，私有 `*Raw` 方法，库未加载时公开方法安全降级（`snapshot` 返回全 0，`history` 清零 `out` 并返回 0，`push` 返回 `false`）。

```java
public final class CadenceNative {
    public static void reset();
    public static void setTarget(double spm);
    public static void setSampleRate(double hz);   // 合法范围 50–2000 Hz
    public static boolean push(float x, float y, float z, long tsNanos);   // 返回 push 后 tracking
    /** [cadence, avg, max, accuracy, activeSec, steps, target, tracking(0/1), envelope, accuracyValid(0/1), trackedSteps] */
    public static double[] snapshot();
    /** 写入 out，前部不足补 0，超 60 点尾部清零；返回有效点数 */
    public static int history(float[] out);
}
```

JNI `pushRaw` 返回 `jboolean`；`snapshotRaw` 固定 11 字段，索引 0–10 依次为 `cadence`、`avg`、`max`、`accuracy`、`activeSec`、`steps`、`target`、`tracking`（0/1）、`envelope`、`accuracyValid`（0/1）、`trackedSteps`；`historyRaw` 将整个 `out` 先清零，写入 `min(length, 60)` 个点，`length > 60` 时尾部保持 0。

### 4.4 界面接线

- `CadenceRingView` 自绘圆环弧与目标刻度，不绘制文字；中心数字、标签、副行由叠放的 `TextView` 承载。
- `CadenceChartView` 自绘 60 点曲线、目标虚线、渐变填充。
- `CadenceStatsDialog` 承载面板，持有 1 s 刷新回调，关闭时移除；跟拍率按 `accuracyValid` 决定是否显示 `—`，当前偏差文本与配色按取整后的整数判定，native 不可用或目标 ≤ 0 时回退到当前 BPM。
- `MainActivity` 在现有 1 s `timerRunnable` 内读取快照并刷新环形、步数；暂停/停止分支补一次刷新，避免停留在旧值。
- 停止状态下 `tvPrimaryValue` 显示目标 BPM，`layoutCadenceTap` 点击打开 BPM 弹窗；`animateBpmChange` 在运行中缩放 `tvTargetValue`，停止态缩放 `tvPrimaryValue`。
- 锁定范围按现状：禁用主界面 BPM 调节（含环心 `layoutCadenceTap` 弹窗）、音量、增益、启停、重启；环形、步数、统计入口正常刷新，设置抽屉（语言/主题/重音/音色/日志）不锁定。

### 4.5 日志

统一走 `Logx` 门面，tag 为 `RunBeat-Cadence`，禁止逐样本输出。

| 级别 | 事件 | 内容 |
| --- | --- | --- |
| `error` | 传感器缺失 / `registerListener` 失败 | 失败锁存，只报一次；传感器缺失时界面显示「本机不支持步频检测」（`msg_no_sensor` / `!cadenceSupported`），仅注册失败（`cadenceSupported` 仍为 true）显示等待步伐 |
| `warn` | 校准完成后实测采样率偏离当前生效基准超过 2% / 超出范围 | 校准完成后运行中偏离超过 2% 且实测在 50–2000 Hz 内记 `rate rebalanced calibrated=… actual=…` 并重算带通；首次与后续窗口超出 50–2000 Hz 记 `rate ignored out of range actual=…` 且不更新基准（首次校准前保持未校准，首个合法窗口才完成校准） |
| `info` | 传感器起停、会话边界、首次采样率校准 | `sensor started/stopped`、`sensor session start requestedHz=200`（新 Service/CadenceSensor 实例首次 start，仅一次；只重置采样率校准与流窗口并 `SetSampleRate(200)`，不重置累计统计/历史）、`rate calibrated requested=… actual=…`（首个合法窗口完成首次校准，仅一次） |
| `info` | 新进程 native 初始化（tag `RunBeat-Native`） | `nativeInit`：仅新进程首次初始化 native 引擎时记录，对应全新 `gDetector`；回放以此为进程边界执行完整重置 |
| `info` | 跟踪边界 | `tracking acquired spm=… steps=…` / `tracking lost steps=… sec=…` |
| `info` | 会话小结 | START / RESTART / 各完全停止入口时 `session avg/max/acc/steps/sec`（不含 `trackedSteps`），步数为 0 不写 |
| `debug` | 周期汇总 | 跟踪中 1 s、空闲 5 s；`cadence/avg/max/acc/steps/env/tracking/requestedHz/actualHz/trackedSteps` |

汇总行两档密度的原因：跟踪中要保留标定与复盘所需的分辨率，空闲时全是 `cadence=0 tracking=0`，按 1 Hz 打点会让文件轮转的可回溯时长从约 3 小时掉到 2.2 小时。真机标定时只看 `tracking=1` 的段落即可。

### 4.6 文案

步频相关文案（`label_*` / `msg_*` / `desc_cadence*`）在 `android/app/src/main/res/values/strings.xml` 与 `values-en/strings.xml` 成对同步，key 以资源文件为准。

颜色新增 `cadence_warn` `#FFC107`、`cadence_bad` `#F44336`。

---

## 5. iOS 复用

iOS 端尚未接入，当前仅 Android 实现；以下为设计复用规范。

- `AudioEngineBridge.h/.mm` 增加 `reset / setTarget / setSampleRate / push / snapshot / history`，内部 `#include "CadenceDetector.hpp"` 持有同一实例。
- Swift 侧 `CadenceMonitor` 用 `CMMotionManager` 以 200 Hz 推送加速度，1 s 读取快照。
- 原始加速度计无需 `NSMotionUsageDescription`。
- 界面复刻同一结构：`CadenceRingView`、`CadenceChartView`、统计面板；`Localizable.strings` 双份补齐。
- C++ 层不改动。

---

## 6. 测试与验收

### 6.1 单测

合成三轴加速度：`9.81 + 摆臂 1.5Hz + 落脚冲击串 + 噪声`，200 Hz 采样并叠加 ≤ ±2.5 ms 时间戳抖动：

| 用例 | 断言 |
| --- | --- |
| 120 / 150 / 180 / 210 SPM 稳态 | 收敛后误差 ≤ 2 |
| 白噪声、静止 | `tracking == false`，`cadenceSpm == 0`，`steps == 0` |
| 2 s 断流后恢复 | 断流首样本立即清 episode（`!tracking`、`cadenceSpm == 0`），步数/有效时长/历史冻结；恢复后重新资格确认并继续累计（180±3） |
| `Reset()` | 跟踪/步数/`trackedSteps`/有效时长/历史清零；Reset 后保留目标 BPM 与采样率；空历史 CopyHistory 输出全零 |
| 5 ms 基准 ±2.5 ms 抖动（2.5–7.5 ms 间隔） | 180±3 |
| 目标切换 | 跟拍率按新目标继续累计 |
| 离群间隔 | 单次 2 倍间隔不改变中位数结果，计入步数 |
| 100 Hz 输入 | 带通按实测速率重算后仍保持 ±3 |
| 步频斜坡 150→190 / 8s | 终值 190±4（不测滞后） |
| 冲刺 180→240 / 3s | 终值 240±4，峰值 ≤245，每 0.5s 上升 ≤12，资格确认前（4.5s）仍显示 0 |
| 减速 190→160 / 5s | 终值 160±4，2.5s 时高于终值 >10 |
| 停止 180→静止 | 喂 3s 静止信号后 `!tracking && cadenceSpm == 0`；随后切 120 SPM，首值偏离旧 180 >10，终值 120±5 |
| 走路 110 SPM | 110±4，不被下限裁剪 |
| 粗差注入（170 SPM 每 3 拍额外冲击） | 终值 170±6，峰值 ≤190 |
| 起步（站立→170） | 2s / 4.5s / 5s 时仍不 tracking 且显示 0；6.5s 时 tracking 且 170±5 |
| 资格门槛（120 / 174 / 260） | 5 s 前不 tracking 且显示 0；约 5–5.9 s 内首次 tracking，首值误差 ≤5，稳态误差 ≤2 |
| 资格间隔数（82 SPM，间隔 0.73 s） | 7 个有效接受间隔（已过 5 s）仍不 tracking；第 8 个后 tracking 且 90±1 |
| 资格中断（gap / 超时 / >1.5 s 长间隔） | 已累计 4.8 s 仍不 tracking；中断后 1.5 s 内仍不显示；恢复后再累计 5 s 内重新 tracking（180±3） |
| 连续离群 | 3 次离群保持 tracking；第 4 次立即清 episode（`cadenceSpm == 0`、`!tracking`），重新累计 5 s 后恢复（222.2±3） |
| 间隔边界 | 0.22 s 接受；0.22 s−ε 拒绝 |
| `trackedSteps` | 资格确认期 `steps > 0` 但 `trackedSteps == 0`；稳定跟踪时与 `avgSpm×activeSec/60` 误差 ≤2；中断保留、Reset 清零 |
| 跟拍率 `accuracyValid` | 跟踪后 `activeSec ≥ 0.5` 但 settle 未满 2 s 时 `accuracyValid == false` 且 `accuracy == 0`；再 2.5 s 后 valid 且 >0.5 |

当前参数的回归基线：短于 0.22 s 的触发丢弃（不计步、不清离群计数）、有效间隔 0.22–1.50 s、中位窗口 7、资格确认累计 ≥5 s 且 ≥8 个有效接受间隔、连续 4 次离群清 episode 并重新资格确认、gap / 非有限 / `SetSampleRate` / 2.5 s 超时清除 episode。回归覆盖：240–260 SPM 稳态与 ±3% 间隔抖动、起步漏第 2 步后收敛、稀疏步点超时退出、停止后换步频收敛、空闲后直接对齐新步频、无 Push 暂停保持统计与历史、连续 NaN 清除跟踪、运行中采样率变更与非法采样率拒绝、真实 2 s 断流冻结、CopyHistory 60s 回绕/前部补零/Reset 与空历史清零、减速 190→160、站立→170 起步（5 s 前隐藏、6.5 s 收敛）、资格中断清零、连续离群与短触发离群计数、0.22 s 边界、`trackedSteps` 口径、`accuracyValid` 阈值、大时间戳跳变有界且不污染历史。

### 6.2 真机验收

- 手持 180 SPM 摆臂跑 1 分钟：读数 176–184，跟拍率 > 85%。
- 口袋、臂包两种放置各跑 1 分钟：无系统性减半。
- 静止 5 秒：环心回到 `—`，统计停止增长。
- 暂停：停止采样，最后一次读数变灰，统计冻结；恢复后累计统计与历史保留，但首样本 gap 清 episode，需重新累计约 5 s 且 ≥8 个有效接受间隔后恢复跟踪与主题色。
- 长按停止：全部归零，回到目标 BPM 显示。
- 熄屏 2 分钟：回到前台时长与步数继续增长。
- 无传感器设备：显示不支持提示，节拍器功能正常。

---

## 7. 风险

| 风险 | 应对 |
| --- | --- |
| 阈值依赖手机放置方式 | 包络自适应 + 绝对门限；真机日志标定后固化参数 |
| 部分厂商 ROM 熄屏限制传感器 | 依赖既有前台服务与 `PARTIAL_WAKE_LOCK`；不承诺全部机型 |
| 资格确认延迟约 5 s（累计 ≥5 s 且 ≥8 个有效接受间隔） | 文案标注实时估算；资格确认后稳态波动 ≤ ±2 |
| 跑步中调整目标 BPM | 跟拍率按新目标继续累计，不重算历史 |
| 无加速度计 | 降级提示，不影响节拍器 |
| 200 Hz 采样功耗 | 约 0.5–1 mA；仅在运行且未暂停时开启，与音频播放相比可忽略 |

---

## 8. 实施顺序

| 阶段 | 内容 |
| --- | --- |
| 1 | `CadenceDetector.hpp` + 单测 + CMake，`ctest` 通过 |
| 2 | `cadence_jni.cpp`、`CadenceNative`、`CadenceSensor`、Service 接线 |
| 3 | 环形仪表、曲线、统计面板、主页面重排、中英文案 |
| 4 | 真机标定阈值，回填参数表与 `doc/projectTarget.md` |
