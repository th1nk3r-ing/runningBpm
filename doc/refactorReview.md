# RunBeat Pro 重构 — 剩余状态与执行计划

> 工作状态记录。最新提交：`a1747c9`（步频告警与文档修正）→ `0feffdc`（状态记录）→ `c30e3f4`（Wave 2A）→ `e8a2560`（状态记录）→ `fc90780`（Wave 1）→ `8885c61`（首轮）；本轮复审修复已应用到工作区（未提交），未 push。

## 已完成（不再展开）

- **首轮**（`8885c61`）：65 个 ✅ 小项 + R33 两处替换。
- **Wave 1**（`fc90780`）：C4a/C4b/C5/O7/O8、R6d/T7/T9/T10、A3/A4/R35/R25、R15/R16/R19a、I1+I6/I2b/I3b/I5/R46、R53。验证：C++ 8/8、Android `assembleDebug`、iOS `xcodebuild`。
- **Wave 2A**（`c30e3f4`）：Android R24（新增 `CadenceDisplay` 共享偏差配色/步数/目标格式化，含 B8a）+ R23a（Chart `LinearGradient` 缓存 + `textAlign` 移构造器）+ B8b（删 4 个被覆盖 drawable、12 处布局背景 `@null`）+ B9（`AudioEngine::State` 显式 0/1/2 + JNI `static_assert` + Java `STATE_*` 常量 + `log_jni` 显式级别映射 + Logx 注释同步）。
  - 验证：C++ `ctest` 8/8、Android `assembleDebug`、iOS 冒烟编译成功。
  - 流程：4 修改 subagent → 构建验证 → 4 只读 review（无 Blocker/Major/Minor）→ 2 条 Nit 对抗审查（Logx 注释已改；布局预览空白按结论不处理）→ commit `c30e3f4`。

## 执行流程（后续每波照用）

1. 按文件所有权互斥并行修改（subagent 禁止 commit/push、禁止碰范围外文件）。
2. 主 agent 统一编译/测试：C++ `ctest`、Android `assembleDebug`（`JAVA_HOME="/Applications/Android Studio.app/Contents/jbr/Contents/Home"`）、iOS（如触头文件冒烟 `xcodebuild -target RunBeatPro -sdk iphoneos ... CODE_SIGNING_ALLOWED=NO`）。
3. Step 4：并行只读 review subagent 审该波 diff。
4. 对 review 报出的每个问题再启对抗审查 subagent（默认怀疑）确认是否真问题。
5. 只修确认成立的问题，复验；commit（状态记录单独 docs commit 或按需）。

## 待决策 / 范围约定

- **iOS 暂缓**：I4、R45a、R45d、R47、B3 等 iOS 项暂不做。
- **O17 软限幅：明确不动**（保留 `Limiter::Process` 与现有测试/文档）。
- **R7 chime 去留**：非 iOS 范围可行方案为 **Android-only 删壳留 core**（删 `AudioEngine.java` chime 包装/声明、`aaudio_engine.cpp` chime JNI/globals/加载清理、`AudioEngineRestorer` 停传 `chime.wav`、删 `android/.../chime.wav`；core 与 iOS 不动），或继续暂缓；相关 C3 竞态随之处理。
- **Wave 3（非 iOS）是否纳入**：B7、B5、B1 可选。

## 剩余非 iOS 项（按优先级）

### 待决策后做

- **R7（Android-only 若决定做）**：删 Android chime 壳与默认 `chime.wav` 加载，保留 core 能力；`gen_wav` 的 `sounds/default/chime.wav` 路径错位可一并说明/处理。
- **C3**：`TriggerChime` 与 `Pause/Stop` 竞态；若 R7 保留 chime 接口需控制侧小锁，若删 Android 壳则仅 core API 保留（可暂缓）。

### 行为/清理小项

- **R33 余项（可选）**：`applyAccentColor` 动态设置状态栏颜色（行为变化，需主题手测）。
- **B5（可选）**：包内 `PlaybackRuntimeStore`（只持有 `metronome_runtime` 键/校验）+ `pauseForInterruption`/`handleCallEnded` 两处 `persistPlaybackState()`；不做全入口 funnel、不合并两套 prefs。
- **B7（可选结构）**：60s 回绕/补零/capacity 边界测试已在本次修复补齐；私有 `HistoryRing` 与 `EpisodeState` 仍可选/暂不做。
- **B1（可选）**：`tools/check_resources.py` 轻量资源一致性校验（不做全量生成）。
- **R13**：`Logx.t/TRACE/CRITICAL` 文档化门面，建议保留；若删需同步 `doc/projectTarget.md`。
- **R3**：`Log.hpp Shutdown` 异常清理分支，建议不动；若清理先做异常安全重构（M，暂缓）。
- **新线索（本轮已修复，未提交）**：Service 通知/渠道语言改为跟随 App 语言，与 Activity 保持一致。

## 明确不做

- 🕒 成立但不值得：R18、R23b、R43、R45c2、R29、R32、B1 全量生成、B4 拆 MainActivity、B6a 全量 AAudio 生命周期收敛
- ❌ 不成立：R20（`segmentStart` 在 NaN 时防死循环）
- 布局预览空白（B8b Nit 对抗审查结论）：不值得新增预览样式，保持 `@null`
