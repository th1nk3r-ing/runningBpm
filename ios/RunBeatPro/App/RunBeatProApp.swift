import SwiftUI

@main
struct RunBeatProApp: App {
    @UIApplicationDelegateAdaptor(AppDelegate.self) var appDelegate
    @Environment(\.scenePhase) private var scenePhase
    @State private var appState: AppState

    init() {
        AudioEngineBridge.setupLogging()
        AppDelegate.configureAudioSessionIfNeeded()
        _appState = State(initialValue: AppState())
    }

    var body: some Scene {
        WindowGroup {
            ContentView()
                .environment(appState)
                .preferredColorScheme(.dark)
                .onAppear {
                    HapticManager.prepare()
                }
                .onChange(of: scenePhase) { _, phase in
                    if phase != .active {
                        appState.flushPendingBpmSave()
                    }
                }
        }
    }
}
