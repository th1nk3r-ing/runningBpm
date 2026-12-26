import SwiftUI

@main
struct RunBeatProApp: App {
    @UIApplicationDelegateAdaptor(AppDelegate.self) var appDelegate
    @Environment(\.scenePhase) private var scenePhase
    @State private var appState = AppState()

    var body: some Scene {
        WindowGroup {
            ContentView()
                .environment(appState)
                .preferredColorScheme(.dark)
                .onAppear {
                    HapticManager.prepare()
                    // 音频引擎由 AudioEngineBridge.shared()（首访问时）初始化；
                    // 持久化参数由 AppState 恢复时写入，不在此处重复初始化。
                }
                .onChange(of: scenePhase) { _, phase in
                    if phase != .active {
                        appState.flushPendingBpmSave()
                    }
                }
        }
    }
}
