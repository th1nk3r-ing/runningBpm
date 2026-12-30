import SwiftUI
import Combine

/// 主界面
struct ContentView: View {
    @Environment(AppState.self) private var state
    @Environment(\.scenePhase) private var scenePhase

    @State private var timerCancellable: AnyCancellable? = nil
    @State private var showSettings = false

    var body: some View {
        ZStack {
            ScrollView {
                VStack(spacing: 0) {
                    StatusBarView {
                        showSettings = true
                    }

                    Divider()
                        .background(Color.sectionDivider)
                        .padding(.bottom, 8)

                    BPMDisplayView()
                        .padding(.bottom, 4)

                    TimerView()
                        .padding(.bottom, 12)

                    BPMControlsView()
                        .padding(.bottom, 12)

                    StartPauseButton()
                        .padding(.bottom, 12)

                    Divider()
                        .background(Color.sectionDivider)
                        .padding(.bottom, 8)

                    VolumeRow()
                        .padding(.bottom, 8)
                }
                .padding(.horizontal, 16)
                .padding(.vertical, 12)
            }
            .background(Color.background)
            .accessibilityHidden(showSettings)

            SettingsDrawer(isPresented: $showSettings)
                .zIndex(1)
        }
        .overlay(alignment: .leading) { edgeSwipeArea }
        .background(Color.background)
        .onAppear {
            startTimer()
            setupRemoteCommands()
            updateIdleTimer()
        }
        .onDisappear {
            stopTimer()
            UIApplication.shared.isIdleTimerDisabled = false
        }
        .onChange(of: state.isRunningNotPaused) { _, _ in
            updateIdleTimer()
        }
        .onChange(of: scenePhase) { _, _ in
            updateIdleTimer()
        }
    }

    private func updateIdleTimer() {
        UIApplication.shared.isIdleTimerDisabled = state.isRunningNotPaused && scenePhase == .active
    }

    // MARK: -

    private var edgeSwipeArea: some View {
        Rectangle()
            .fill(Color.clear)
            .frame(width: 16)
            .contentShape(Rectangle())
            .simultaneousGesture(
                DragGesture(minimumDistance: 20)
                    .onEnded { value in
                        let dx = value.translation.width
                        if dx > 60 && dx > abs(value.translation.height) {
                            showSettings = true
                        }
                    }
            )
            .allowsHitTesting(!showSettings)
    }

    // MARK: -

    private func startTimer() {
        // 计时由 AppState 按单调时钟累计，定时器只刷新显示与 Now Playing。
        let timer = Timer.publish(every: 1, on: .main, in: .common).autoconnect()
        timerCancellable = timer.sink { [weak state = state] _ in
            state?.refreshElapsed()
        }
    }

    private func stopTimer() {
        timerCancellable?.cancel()
        timerCancellable = nil
    }

    // MARK: -

    private func setupRemoteCommands() {
        RemoteCommandManager.shared.configure(
            play: { [weak state = state] in
                guard let state else { return false }
                if !state.isRunning { return state.start() }
                if state.isPaused { return state.resume() }
                return false
            },
            pause: { [weak state = state] in
                state?.pause() ?? false
            },
            toggle: { [weak state = state] in
                state?.togglePlayPause() ?? false
            }
        )
    }
}

// MARK: -

extension Color {
    static let background = Color(red: 18/255, green: 18/255, blue: 18/255)  // #121212
    static let textPrimary = Color.white
    static let textSecondary = Color(white: 0.71)  // #B5B5B5
    static let textTimer = Color(white: 0.88)  // #E0E0E0
    static let controlBg = Color(red: 42/255, green: 42/255, blue: 42/255)  // #2A2A2A
    static let sectionDivider = Color(white: 0.15)
    static let drawerRowBackground = Color(white: 0.12)
    static let pickerUnselectedText = Color(white: 0.8)
}

extension View {
    func lockedStyle(_ locked: Bool) -> some View {
        self.disabled(locked).opacity(locked ? 0.6 : 1.0)
    }
}
