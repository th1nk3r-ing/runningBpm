import SwiftUI

struct StatusBarView: View {
    @Environment(AppState.self) private var state
    let onOpenSettings: () -> Void
    @State private var unlockProgress: CGFloat = 0.0
    @State private var isUnlocking = false
    @GestureState private var isPressing = false
    @State private var unlockWorkItem: DispatchWorkItem?
    @State private var unlockGeneration = 0

    private let unlockDuration: TimeInterval = 1.2

    var body: some View {
        HStack(spacing: 0) {
            Button {
                onOpenSettings()
            } label: {
                Image(systemName: "gearshape")
                    .font(.system(size: 20))
                    .foregroundColor(state.accentColor)
                    .frame(width: 44, height: 44)
            }
            .accessibilityLabel(state.localized("desc_settings"))
            .padding(.trailing, 8)

            Circle()
                .fill(state.isRunningNotPaused ? Color.green : Color.gray)
                .frame(width: 10, height: 10)
                .padding(.trailing, 8)

            Text(statusText)
                .font(.system(size: 15, weight: .regular))
                .foregroundColor(.textPrimary)
                .frame(maxWidth: .infinity, alignment: .leading)

            lockButton
        }
    }

    // MARK: -

    private var statusText: String {
        if !state.isRunning {
            return state.localized("status_stopped")
        } else if state.isPaused {
            return state.localized("status_paused")
        } else {
            return state.localized("status_running")
        }
    }

    // MARK: -

    private var lockButton: some View {
        ZStack {
            if isUnlocking {
                Circle()
                    .stroke(Color.controlBg, lineWidth: 3)
                    .frame(width: 62, height: 62)
                Circle()
                    .trim(from: 0, to: unlockProgress)
                    .stroke(state.accentColor, lineWidth: 3)
                    .frame(width: 62, height: 62)
                    .rotationEffect(.degrees(-90))
            }

            Image(systemName: state.isLocked ? "lock.fill" : "lock.open")
                .font(.system(size: 20))
                .foregroundColor(state.isLocked ? .textSecondary : state.accentColor)
                .frame(width: 50, height: 50)
        }
        .frame(width: 72, height: 72)
        .contentShape(Rectangle())
        .gesture(
            DragGesture(minimumDistance: 0)
                .updating($isPressing) { _, pressing, _ in
                    pressing = true
                }
        )
        .onChange(of: isPressing) { _, pressing in
            if pressing {
                handleLockAction()
            } else if isUnlocking {
                cancelUnlock()
            }
        }
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(state.localized(state.isLocked ? "desc_unlock" : "desc_lock"))
        .accessibilityAddTraits(.isButton)
        .accessibilityAction {
            handleLockAction()
        }
        .onDisappear {
            cancelUnlock()
        }
    }

    // MARK: -

    private func handleLockAction() {
        if state.isLocked {
            startUnlock()
        } else {
            lock()
        }
    }

    private func lock() {
        state.isLocked = true
        HapticManager.lockFeedback()
    }

    private func startUnlock() {
        unlockWorkItem?.cancel()
        unlockGeneration += 1
        let generation = unlockGeneration
        isUnlocking = true
        unlockProgress = 0.0

        withAnimation(.linear(duration: unlockDuration)) {
            unlockProgress = 1.0
        }

        let item = DispatchWorkItem { [weak state = state] in
            guard let state = state,
                  self.unlockGeneration == generation,
                  self.isUnlocking else { return }
            self.unlockWorkItem = nil
            state.isLocked = false
            self.isUnlocking = false
            self.unlockProgress = 0.0
            HapticManager.lockFeedback()

            // 解锁后若运行中，重新启动自动锁定
            if state.isRunningNotPaused {
                state.scheduleAutoLock()
            }
        }
        unlockWorkItem = item
        DispatchQueue.main.asyncAfter(deadline: .now() + unlockDuration, execute: item)
    }

    private func cancelUnlock() {
        unlockWorkItem?.cancel()
        unlockWorkItem = nil
        unlockGeneration += 1
        isUnlocking = false
        unlockProgress = 0.0
    }
}
