import SwiftUI

struct StartPauseButton: View {
    @Environment(AppState.self) private var state

    var body: some View {
        Button {
            performAction()
            HapticManager.tap()
        } label: {
            Text(buttonLabel)
                .font(.system(size: 18, weight: .semibold))
                .foregroundColor(.textPrimary)
                .frame(maxWidth: .infinity)
                .frame(height: 60)
                .background(
                    RoundedRectangle(cornerRadius: 12)
                        .fill(state.accentColor)
                )
        }
        .lockedStyle(state.isLocked)
    }

    private var buttonLabel: String {
        if !state.isRunning {
            return state.localized("btn_start")
        } else if state.isPaused {
            return state.localized("btn_resume")
        } else {
            return state.localized("btn_pause")
        }
    }

    private func performAction() {
        if !state.isRunning {
            state.start()
        } else if state.isPaused {
            state.resume()
        } else {
            state.pause()
        }
    }
}
