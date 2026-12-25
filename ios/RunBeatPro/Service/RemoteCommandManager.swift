import MediaPlayer
import AVFoundation
import Foundation

/// 与其它音频 App 共存：有其它音频在播时让出控制中心（清空 NowPlaying、禁用命令），避免劫持锁屏/耳机线控，否则恢复命令与最近快照。
final class RemoteCommandManager {

    static let shared = RemoteCommandManager()

    private let commandCenter = MPRemoteCommandCenter.shared()
    private var onPlay: (() -> Void)?
    private var onPause: (() -> Void)?
    private var onToggle: (() -> Void)?

    /// 让出控制权后重新夺回时可立即恢复卡片
    private var pendingInfo: [String: Any]?
    /// 当前是否已让出控制中心（幂等闸门，避免重复开关/刷屏）
    private var hasYielded = false

    // MARK: - 后台定期探测

    /// 系统无其它音频启停通知且 SwiftUI 后台计时器可能停止，故用后台 DispatchSourceTimer 探测 isOtherAudioPlaying
    private let timerQueue = DispatchQueue(
        label: "com.runbeat.remotecommand.availability",
        qos: .utility
    )
    private var availabilityTimer: DispatchSourceTimer?
    private let availabilityInterval: TimeInterval = 2.0

    private init() {
        setupCommands()
    }

    deinit {
        stopAvailabilityTimer()
    }

    // MARK: - Setup

    /// - Parameters:
    ///   - onPlay:  继续回调
    ///   - onPause: 暂停回调
    ///   - onToggle: START（停止状态下）
    func configure(
        play: @escaping () -> Void,
        pause: @escaping () -> Void,
        toggle: @escaping () -> Void
    ) {
        onPlay = play
        onPause = pause
        onToggle = toggle
        refreshAvailability()
        startAvailabilityTimer()
    }

    private func setupCommands() {
        commandCenter.playCommand.addTarget { [weak self] _ in
            guard let self, !self.hasYielded else { return .commandFailed }
            self.onPlay?()
            return .success
        }
        commandCenter.pauseCommand.addTarget { [weak self] _ in
            guard let self, !self.hasYielded else { return .commandFailed }
            self.onPause?()
            return .success
        }
        commandCenter.togglePlayPauseCommand.addTarget { [weak self] _ in
            guard let self, !self.hasYielded else { return .commandFailed }
            self.onToggle?()
            return .success
        }
    }

    // MARK: - 定期探测定时器

    private func startAvailabilityTimer() {
        guard availabilityTimer == nil else { return }
        guard onPlay != nil || onPause != nil || onToggle != nil else { return }

        let timer = DispatchSource.makeTimerSource(queue: timerQueue)
        timer.schedule(
            deadline: .now() + availabilityInterval,
            repeating: availabilityInterval,
            leeway: .milliseconds(500)
        )
        timer.setEventHandler { [weak self] in
            guard let self else { return }
            // isOtherAudioPlaying 读取线程安全，可在后台队列读
            let yield = AVAudioSession.sharedInstance().isOtherAudioPlaying
            DispatchQueue.main.async { [weak self] in
                self?.applyOwnership(yield: yield)
            }
        }
        timer.resume()
        availabilityTimer = timer
    }

    private func stopAvailabilityTimer() {
        availabilityTimer?.setEventHandler {}
        availabilityTimer?.cancel()
        availabilityTimer = nil
    }

    // MARK: - Ownership（控制权归属）

    private var isOtherAudioPlaying: Bool {
        AVAudioSession.sharedInstance().isOtherAudioPlaying
    }

    /// 幂等，可在状态变化 / 音频事件 / 周期探测中频繁调用
    func refreshAvailability() {
        applyOwnership(yield: isOtherAudioPlaying)
    }

    /// 必须在主队列调用（命令开关与 NowPlaying 均为主线程资源）
    private func applyOwnership(yield: Bool) {
        guard yield != hasYielded else {
            // 已让出时持续清空 NowPlaying，防止被外部误写
            if yield { MPNowPlayingInfoCenter.default().nowPlayingInfo = nil }
            return
        }
        hasYielded = yield
        commandCenter.playCommand.isEnabled = !yield
        commandCenter.pauseCommand.isEnabled = !yield
        commandCenter.togglePlayPauseCommand.isEnabled = !yield
        if yield {
            MPNowPlayingInfoCenter.default().nowPlayingInfo = nil
            AudioEngineBridge.logInfo("RemoteCommand", message: "其它音频在播，让出系统控制中心")
        } else {
            MPNowPlayingInfoCenter.default().nowPlayingInfo = pendingInfo
            AudioEngineBridge.logInfo("RemoteCommand", message: "无其它音频，恢复锁屏控制")
        }
    }

    // MARK: - Now Playing Info

    func updateNowPlaying(bpm: Double, elapsed: Int, isPaused: Bool) {
        let info: [String: Any] = [
            MPMediaItemPropertyTitle: "RunBeat Pro",
            MPMediaItemPropertyArtist: "\(Int(bpm)) BPM · 跑步节拍器",
            MPNowPlayingInfoPropertyElapsedPlaybackTime: TimeInterval(elapsed),
            MPMediaItemPropertyPlaybackDuration: TimeInterval(0),  // 直播/无限时长
            MPNowPlayingInfoPropertyPlaybackRate: isPaused ? 0.0 : 1.0,
        ]
        pendingInfo = info

        if isOtherAudioPlaying {
            applyOwnership(yield: true)
        } else {
            applyOwnership(yield: false)
            MPNowPlayingInfoCenter.default().nowPlayingInfo = info
        }
        // 音频状态变化通常也是「其它音频出现 / 消失」的时机，确保后台探测在跑。
        startAvailabilityTimer()
    }

    func clearNowPlaying() {
        pendingInfo = nil
        MPNowPlayingInfoCenter.default().nowPlayingInfo = nil
    }
}
