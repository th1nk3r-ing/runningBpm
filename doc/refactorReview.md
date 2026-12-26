# RunBeat Pro 重构 — 剩余状态与执行计划

> 未跟踪工作记录，不随 commit 提交。最新提交：`fc90780`（Wave 1）在 `8885c61`（首轮）之上；工作区干净（仅本文件未跟踪），未 push。

## 已完成（不再展开）

- **首轮**（`8885c61`）：65 个 ✅ 小项 + R33 两处替换（C++/Android/iOS/测试/文档）。
- **Wave 1**（`fc90780`）：C4a/C4b/C5/O7/O8、R6d/T7/T9/T10、A3/A4/R35/R25、R15/R16/R19a、I1+I6/I2b/I3b/I5/R46、R53。
  - 验证：C++ `ctest` 8/8、Android `assembleDebug`、iOS `xcodebuild -target RunBeatPro -sdk iphoneos` 通过。
  - 流程：6 修改 subagent → 构建验证 → 6 只读 review subagent（无 Blocker/Major/Minor，仅 1 个 Nit）→ 对抗审查确认 Nit 成立并清理 → commit `fc90780`。

## 执行流程（后续每波照用）

1. 按文件所有权互斥并行修改（subagent 禁止 commit/push、禁止碰范围外文件）。
2. 主 agent 统一编译/测试：C++ `ctest`、Android `assembleDebug`（`JAVA_HOME="/Applications/Android Studio.app/Contents/jbr/Contents/Home"`）、iOS `xcodebuild -target RunBeatPro -sdk iphoneos ... CODE_SIGNING_ALLOWED=NO`。
3. Step 4：并行只读 review subagent 审该波 diff。
4. 对 review 报出的每个问题，再启对抗审查 subagent（默认怀疑）确认是否真问题。
5. 只修确认成立的问题，复验；commit（本文件保持未跟踪，不提交）。

## 待决策

- **R7 chime 去留**：删壳留 core（S，推荐）/ 连 core 全删（M）/ 保留并接线（M）。Android 每次 `MainActivity.onCreate` 仍加载 `chime.wav`；iOS 无 chime 资产；`gen_wav` 输出 `sounds/default/chime.wav` 与 Android 加载的 `assets/chime.wav` 错位。
- **I4 中断挂起语义**：挂起期间 UI 是否显示暂停、是否允许用户操作。
- **O17 软限幅**：是否删除 test-only 软限幅并补强硬限幅测试。
- **Wave 3 是否纳入**：B3/B7/B9/B5/B1（可选结构重构）。

## Wave 2（下一轮，行为与状态同步）

- **I4** iOS 中断挂起同步（依赖语义决策；独占 `AudioEngineBridge.h/.mm` + `AppState.swift` + 相关视图）
- **R45a** iOS `togglePlayback()` 统一（依赖 I4；不能加 `isLocked`）
- **R45d** iOS `controlCardBackground`（TimerView 显式 0.5）
- **R47** RemoteCommandManager 归属决策化简
- **R24 + R23a** Android 偏差配色/格式化 helper、`LinearGradient` 缓存
- **B8b** Android 方案 A：删 4 个被 Java 覆盖的 drawable + 12 处 `@null`
- **O17**（若决定删软限幅）
- **R7 / C3**（若决定 chime 去留）
- **R33 余项**（可选状态栏颜色修复）
- 其他 🔧：R3（建议不动；若动先做异常安全重构 M）、R13（保留或删并同步文档）、B5 可选、B8a 并入 R24、B9 State 显式值/static_assert + Java 常量
- 未验证新线索：Service 通知语言跟随系统 locale 而 Activity 跟随 prefs，可能中英不一致

## Wave 3（可选结构重构）

- **B3** iOS 桥接：先 `LogBridge`（S），再 `AudioUnitDriver` 注入 `AudioEngine*`（S/M）；WAV 等 R7；AVAudioSession 状态合并另定
- **B7** CadenceDetector：先补 60s 回绕/补零/capacity 边界测试 + R6 小项，再私有 `HistoryRing`；EpisodeState 暂不做
- **B9** 跨语言协议：State 显式 0/1/2 + static_assert + Java `STATE_*` 常量；Log 显式 switch 可选；Snapshot 暂缓
- **B5** 可选 `PlaybackRuntimeStore`（runtime prefs）+ 两处 `commitPlaybackState()`
- **B1** 可选 `tools/check_resources.py` 轻量校验（不做全量生成）

## 明确不做

- 🕒 成立但不值得：R18、R23b、R43、R45c2、R29、R32、B1 全量生成、B4 拆 MainActivity、B6a 全量 AAudio 生命周期收敛
- ❌ 不成立：R20（`segmentStart` 在 NaN 时防死循环）
- ⚠️ 已决策暂缓：R3 异常清理分支（建议不动）；R13 保留文档化 Logx API（若要删需同步文档）
