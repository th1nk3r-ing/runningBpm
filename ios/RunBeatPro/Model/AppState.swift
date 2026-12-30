import SwiftUI
import Combine

/// 所有 UI 组件单向依赖此模型
@Observable
final class AppState {

    /// init 恢复持久化状态期间抑制属性 didSet 的副作用（桥接推送、保存与日志）。
    @ObservationIgnored private var isRestoring = true
    @ObservationIgnored private var bpmLogWorkItem: DispatchWorkItem?
    @ObservationIgnored private var bpmSaveWorkItem: DispatchWorkItem?
    /// 本次 isLocked 变化是否来自 60s 自动锁定。
    @ObservationIgnored private var autoLockPending = false

    private var bpmText: String {
        String(format: "%.1f", bpm)
    }

    private func logUI(_ message: String) {
        AudioEngineBridge.logInfo("RunBeat-UI", message: message)
    }

    // MARK: - BPM

    var bpm: Double = 180.0 {
        didSet {
            guard !isRestoring else { return }
            guard oldValue != bpm else { return }
            AudioEngineBridge.shared().setBpm(bpm)
            scheduleBpmSave()
            updateNowPlaying()
        }
    }

    // MARK: - Engine State

    var isRunning: Bool = false
    var isPaused: Bool = false

    var isRunningNotPaused: Bool { isRunning && !isPaused }

    // MARK: - Timer

    var elapsedSeconds: Int = 0 {
        didSet {
            updateNowPlaying()
        }
    }

    /// 单调时钟分段累计：运行段累加，暂停/停止封段，避免系统时间跳变。
    @ObservationIgnored private var elapsedAccumulated: TimeInterval = 0
    @ObservationIgnored private var elapsedSegmentStart: TimeInterval?

    private func startElapsedSegment() {
        guard isRunningNotPaused, elapsedSegmentStart == nil else { return }
        elapsedSegmentStart = ProcessInfo.processInfo.systemUptime
    }

    private func sealElapsedSegment() {
        guard let start = elapsedSegmentStart else { return }
        elapsedAccumulated += ProcessInfo.processInfo.systemUptime - start
        elapsedSegmentStart = nil
    }

    private func resetElapsed() {
        elapsedSegmentStart = nil
        elapsedAccumulated = 0
        elapsedSeconds = 0
    }

    func refreshElapsed() {
        guard isRunningNotPaused else { return }
        let segment = elapsedSegmentStart.map { ProcessInfo.processInfo.systemUptime - $0 } ?? 0
        elapsedSeconds = Int(elapsedAccumulated + segment)
    }

    var timerDisplay: String {
        let h = elapsedSeconds / 3600
        let m = (elapsedSeconds % 3600) / 60
        let s = elapsedSeconds % 60
        return String(format: "%02d:%02d:%02d", h, m, s)
    }

    var bpmDisplay: String {
        String(Int(bpm))
    }

    // MARK: - Lock

    var isLocked: Bool = false {
        didSet {
            let auto = autoLockPending
            autoLockPending = false
            guard oldValue != isLocked else { return }
            logUI(isLocked ? (auto ? "auto-lock" : "lock") : "unlock")
            if isLocked {
                cancelAutoLock()
            }
        }
    }

    // MARK: - Accent Mode

    var accentMode: Int = 0 {
        didSet {
            guard !isRestoring else { return }
            AudioEngineBridge.shared().setAccentMode(accentMode)
            saveAccentMode()
            if oldValue != accentMode {
                logUI("accent=\(accentMode) \(accentModeName)")
            }
        }
    }

    static let ACCENT_MODE_NAMES_ZH = [
        "全部重音", "全部轻音", "每 2 拍重音", "每 2 拍轻音", "每 4 拍重音", "每 4 拍轻音"
    ]
    static let ACCENT_MODE_NAMES_EN = [
        "All Heavy", "All Light", "Accent Every 2", "Light Every 2", "Accent Every 4", "Light Every 4"
    ]

    var accentModeName: String {
        let names = currentLanguage == "zh" ? Self.ACCENT_MODE_NAMES_ZH : Self.ACCENT_MODE_NAMES_EN
        return names[min(max(accentMode, 0), names.count - 1)]
    }

    // MARK: - Volume

    var tickVolume: Float = 0.8 {    // 0.0 ~ 1.0
        didSet {
            guard !isRestoring else { return }
            AudioEngineBridge.shared().setTickVolume(Double(tickVolume))
            saveVolume()
        }
    }

    // MARK: - Gain Level (x1/x2/x3)

    var gainLevel: Int = 1 {
        didSet {
            if gainLevel < 1 { gainLevel = 1 }
            if gainLevel > 3 { gainLevel = 3 }
            guard !isRestoring else { return }
            AudioEngineBridge.shared().setOutputGain(Double(gainLevel))
            saveGainLevel()
            if oldValue != gainLevel {
                logUI("gain=x\(gainLevel)")
            }
        }
    }

    var gainLabel: String { "x\(gainLevel)" }

    // MARK: - Timbre

    var timbreIndex: Int = 0 {
        didSet {
            guard !isRestoring else { return }
            saveTimbre()
        }
    }

    // MARK: - Theme

    var accentColorIndex: Int = 0 {
        didSet {
            guard !isRestoring else { return }
            saveAccentIndex()
            if oldValue != accentColorIndex {
                logUI("theme=\(accentColorIndex) \(accentColorName)")
            }
        }
    }

    var accentColor: Color {
        Self.ACCENT_COLORS[accentColorIndex]
    }

    static let ACCENT_COLORS: [Color] = [
        Color(red: 1.0, green: 0.42, blue: 0.21),     // #FF6B35
        Color(red: 0.0, green: 0.74, blue: 0.83),      // #00BCD4
        Color(red: 0.61, green: 0.15, blue: 0.69),     // #9C27B0
        Color(red: 0.30, green: 0.69, blue: 0.31),     // #4CAF50
        Color(red: 0.88, green: 0.88, blue: 0.88),     // #E0E0E0
    ]

    static let ACCENT_NAMES_ZH = ["橙焰", "青电", "紫脉", "绿野", "白月"]
    static let ACCENT_NAMES_EN = ["Flame", "Cyan", "Purple", "Green", "White"]

    var accentColorName: String {
        let names = currentLanguage == "zh" ? Self.ACCENT_NAMES_ZH : Self.ACCENT_NAMES_EN
        return names[accentColorIndex]
    }

    // MARK: - Logging

    var logToFile: Bool = true {
        didSet {
            guard !isRestoring else { return }
            guard oldValue != logToFile else { return }
            // 先写这条再摘 sink：关闭时该行必须落盘
            logUI("file log \(logToFile ? "on" : "off")")
            AudioEngineBridge.setFileLoggingEnabled(logToFile)
            saveLogToFile()
        }
    }

    // MARK: - Language

    var currentLanguage: String = "zh" {
        didSet {
            guard !isRestoring else { return }
            saveLanguage()
            if oldValue != currentLanguage {
                logUI("language=\(currentLanguage)")
            }
        }
    }

    func localized(_ key: String) -> String {
        let table = "Localizable"
        let path = Bundle.main.path(forResource: currentLanguage, ofType: "lproj")
        let bundle = path.flatMap { Bundle(path: $0) } ?? .main
        return bundle.localizedString(forKey: key, value: nil, table: table)
    }

    // MARK: - Timbre

    static let TIMBRE_PATHS: [(hi: String, lo: String)] = [
        ("sounds/default/tick_hi.wav",       "sounds/default/tick_lo.wav"),
        ("sounds/audios/BassDrum1.wav",      "sounds/audios/BassDrum2.wav"),
        ("sounds/audios/Clap1.wav",          "sounds/audios/Clap2.wav"),
        ("sounds/audios/Claves1.wav",        "sounds/audios/Claves2.wav"),
        ("sounds/audios/Rimshot1.wav",       "sounds/audios/Rimshot2.wav"),
        ("sounds/audios/downbeat.wav",       "sounds/audios/upbeat.wav"),
    ]

    static let TIMBRE_NAMES_ZH = ["默认", "底鼓", "拍手", "响棒", "边击", "强弱拍"]
    static let TIMBRE_NAMES_EN = ["Default", "Bass Drum", "Clap", "Claves", "Rimshot", "Down/Upbeat"]

    var timbreName: String {
        let names = currentLanguage == "zh" ? Self.TIMBRE_NAMES_ZH : Self.TIMBRE_NAMES_EN
        return names[timbreIndex]
    }

    // MARK: - Lifecycle

    private var audioInterruptionObserver: NSObjectProtocol?
    private var audioStateChangeObserver: NSObjectProtocol?

    init() {
        loadPersistedState()
        isRestoring = false
        audioInterruptionObserver = NotificationCenter.default.addObserver(
            forName: NSNotification.Name.RunBeatAudioInterruptionRequiresPause,
            object: nil,
            queue: .main
        ) { [weak self] _ in
            guard let self, self.isRunning, !self.isPaused else { return }
            self.applyEngineState(running: true, paused: true)
        }
        // 桥接内部转态（如静默流恢复的退避重试成功后真正起声）对 Swift 不可见，
        // 需借通知拉齐 isRunning/isPaused，否则 UI 会停在停止/暂停而音频已在播放。
        audioStateChangeObserver = NotificationCenter.default.addObserver(
            forName: NSNotification.Name.RunBeatAudioStateChanged,
            object: nil,
            queue: .main
        ) { [weak self] _ in
            guard let self else { return }
            let bridge = AudioEngineBridge.shared()
            let running = bridge.isRunning
            let paused = bridge.isPaused
            guard running != self.isRunning || paused != self.isPaused else { return }
            self.applyEngineState(running: running, paused: paused)
            // 桥接内部转态可能伴随音频环境变化，刷新控制中心归属。
            RemoteCommandManager.shared.refreshAvailability()
        }
    }

    deinit {
        if let audioInterruptionObserver {
            NotificationCenter.default.removeObserver(audioInterruptionObserver)
        }
        if let audioStateChangeObserver {
            NotificationCenter.default.removeObserver(audioStateChangeObserver)
        }
    }

    // MARK: - Engine Control

    private func applyEngineState(running: Bool, paused: Bool) {
        let wasRunning = isRunningNotPaused
        if wasRunning {
            sealElapsedSegment()
        }
        isRunning = running
        isPaused = paused
        if running && !paused {
            if !wasRunning {
                startElapsedSegment()
            }
            scheduleAutoLock()
        } else {
            cancelAutoLock()
            elapsedSeconds = Int(elapsedAccumulated)
        }
        updateNowPlaying()
    }

    @discardableResult
    func start() -> Bool {
        guard !isRunning else { return false }
        guard AudioEngineBridge.shared().start(withBpm: bpm) else {
            AudioEngineBridge.logWarn("RunBeat-UI", message: "start failed: engine unavailable")
            return false
        }
        logUI("start bpm=\(bpmText)")
        resetElapsed()
        isRunning = true
        isPaused = false
        startElapsedSegment()
        updateNowPlaying()
        scheduleAutoLock()
        return true
    }

    @discardableResult
    func pause() -> Bool {
        guard isRunning && !isPaused else { return false }
        logUI("pause")
        sealElapsedSegment()
        isPaused = true
        AudioEngineBridge.shared().pause()
        elapsedSeconds = Int(elapsedAccumulated)
        updateNowPlaying()
        cancelAutoLock()
        return true
    }

    @discardableResult
    func resume() -> Bool {
        guard isRunning && isPaused else { return false }
        guard AudioEngineBridge.shared().resume() else {
            AudioEngineBridge.logWarn("RunBeat-UI", message: "resume failed: stream unavailable")
            return false
        }
        logUI("resume bpm=\(bpmText)")
        isPaused = false
        startElapsedSegment()
        updateNowPlaying()
        scheduleAutoLock()
        return true
    }

    func restart() {
        resetElapsed()
        AudioEngineBridge.shared().stop()
        guard AudioEngineBridge.shared().start(withBpm: bpm) else {
            isRunning = false
            isPaused = false
            cancelAutoLock()
            updateNowPlaying()
            AudioEngineBridge.logWarn("RunBeat-UI", message: "restart failed: engine unavailable")
            return
        }
        logUI("restart bpm=\(bpmText)")
        isRunning = true
        isPaused = false
        startElapsedSegment()
        updateNowPlaying()
        scheduleAutoLock()
    }

    @discardableResult
    func togglePlayPause() -> Bool {
        if !isRunning { return start() }
        if isPaused { return resume() }
        return pause()
    }

    func adjustBpm(delta: Int) {
        var newBpm = bpm + Double(delta)
        newBpm = max(120.0, min(220.0, newBpm))
        if newBpm != bpm {
            bpm = newBpm
            scheduleBpmLog()
        }
    }

    func logVolumeCommitted() {
        logUI("volume=\(Int((tickVolume * 100).rounded()))")
    }

    private func scheduleBpmLog() {
        bpmLogWorkItem?.cancel()
        let item = DispatchWorkItem { [weak self] in
            guard let self else { return }
            self.logUI("bpm=\(self.bpmText)")
        }
        bpmLogWorkItem = item
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.4, execute: item)
    }

    func cycleGain() {
        gainLevel = gainLevel % 3 + 1
    }

    func loadTimbre(at index: Int) {
        guard index >= 0, index < Self.TIMBRE_PATHS.count else {
            AudioEngineBridge.logWarn("RunBeat-UI", message: "timbre load failed: \(index)")
            return
        }
        let paths = Self.TIMBRE_PATHS[index]
        // Xcode copies these WAVs to the bundle root; resolve their basename, not
        // the Android-style "sounds/..." asset path stored in TIMBRE_PATHS.
        let hiName = ((paths.hi as NSString).lastPathComponent as NSString).deletingPathExtension
        let loName = ((paths.lo as NSString).lastPathComponent as NSString).deletingPathExtension
        let names = currentLanguage == "zh" ? Self.TIMBRE_NAMES_ZH : Self.TIMBRE_NAMES_EN
        let name = names[index]
        let directHiURL = Bundle.main.url(forResource: hiName, withExtension: "wav")
        let directLoURL = Bundle.main.url(forResource: loName, withExtension: "wav")
        guard let hiURL = directHiURL, let loURL = directLoURL else {
            AudioEngineBridge.logWarn("RunBeat-UI", message: "timbre asset missing: \(index) \(name)")
            return
        }
        guard AudioEngineBridge.shared().loadTickHi(withFileURL: hiURL, tickLo: loURL) else {
            AudioEngineBridge.logWarn("RunBeat-UI", message: "timbre load failed: \(index) \(name)")
            return
        }
        timbreIndex = index
        if !isRestoring {
            logUI("timbre=\(index) \(name)")
        }
    }

    // MARK: - Lock

    private var autoLockWorkItem: DispatchWorkItem?

    func scheduleAutoLock() {
        cancelAutoLock()
        let item = DispatchWorkItem { [weak self] in
            guard let self = self, self.isRunning, !self.isPaused, !self.isLocked else { return }
            self.autoLockPending = true
            self.isLocked = true
        }
        autoLockWorkItem = item
        DispatchQueue.main.asyncAfter(deadline: .now() + 60, execute: item)
    }

    func cancelAutoLock() {
        autoLockWorkItem?.cancel()
        autoLockWorkItem = nil
    }

    // MARK: - NowPlaying

    /// Now Playing 统一入口：仅运行中发布（暂停时播放速率为 0），停止态清除卡片。
    private func updateNowPlaying() {
        guard isRunning else {
            RemoteCommandManager.shared.clearNowPlaying()
            return
        }
        RemoteCommandManager.shared.updateNowPlaying(
            bpm: bpm,
            elapsed: elapsedSeconds,
            isPaused: isPaused
        )
    }

    // MARK: - Persistence

    func flushPendingBpmSave() {
        guard let item = bpmSaveWorkItem else { return }
        item.cancel()
        UserDefaults.standard.set(bpm, forKey: "bpm")
        bpmSaveWorkItem = nil
    }

    private func scheduleBpmSave() {
        // 防抖：300ms 后保存
        bpmSaveWorkItem?.cancel()
        let item = DispatchWorkItem { [weak self] in
            guard let self else { return }
            UserDefaults.standard.set(self.bpm, forKey: "bpm")
            self.bpmSaveWorkItem = nil
        }
        bpmSaveWorkItem = item
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.3, execute: item)
    }

    private func saveVolume() {
        UserDefaults.standard.setValue(Int((tickVolume * 100).rounded()), forKey: "tick_volume")
    }

    private func saveAccentMode() {
        UserDefaults.standard.setValue(accentMode, forKey: "accent_mode")
    }

    private func saveGainLevel() {
        UserDefaults.standard.setValue(gainLevel, forKey: "gain_level")
    }

    private func saveTimbre() {
        UserDefaults.standard.setValue(timbreIndex, forKey: "timbre")
    }

    private func saveAccentIndex() {
        UserDefaults.standard.setValue(accentColorIndex, forKey: "accent_index")
    }

    private func saveLanguage() {
        UserDefaults.standard.setValue(currentLanguage, forKey: "language")
    }

    private func saveLogToFile() {
        UserDefaults.standard.setValue(logToFile, forKey: "log_to_file")
    }

    private func loadPersistedState() {
        let ud = UserDefaults.standard

        let storedBpm = ud.double(forKey: "bpm")
        if storedBpm.isFinite && storedBpm > 0 {
            let clamped = min(220.0, max(120.0, storedBpm))
            bpm = (clamped * 10).rounded() / 10
        } else {
            bpm = 180.0
        }

        let storedVolume = (ud.object(forKey: "tick_volume") as? Int) ?? 80
        tickVolume = Float(min(100, max(0, storedVolume))) / 100.0

        if let savedMode = ud.object(forKey: "accent_mode") as? Int, savedMode >= 0, savedMode <= 5 {
            accentMode = savedMode
        } else {
            // 旧版布尔键 accent 迁移（缺省视为开启）
            accentMode = (ud.object(forKey: "accent") as? Bool ?? true) ? 0 : 1
            ud.set(accentMode, forKey: "accent_mode")
        }
        gainLevel = ud.integer(forKey: "gain_level")

        let savedTimbre = ud.integer(forKey: "timbre")
        let initialTimbre = (savedTimbre >= 0 && savedTimbre < Self.TIMBRE_PATHS.count) ? savedTimbre : 0

        let savedAccentIdx = ud.integer(forKey: "accent_index")
        if savedAccentIdx >= 0 && savedAccentIdx < Self.ACCENT_COLORS.count {
            accentColorIndex = savedAccentIdx
        }

        logToFile = (ud.object(forKey: "log_to_file") as? Bool) ?? true

        currentLanguage = ud.string(forKey: "language") ?? "zh"

        // 恢复期 didSet 副作用已跳过：显式把恢复值推送到桥接。
        let bridge = AudioEngineBridge.shared()
        bridge.setBpm(bpm)
        bridge.setTickVolume(Double(tickVolume))
        bridge.setOutputGain(Double(gainLevel))
        bridge.setAccentMode(accentMode)

        loadTimbre(at: initialTimbre)
    }
}
