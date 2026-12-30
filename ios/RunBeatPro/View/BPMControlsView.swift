import SwiftUI

struct BPMControlsView: View {
    @Environment(AppState.self) private var state

    @State private var holdTimer: Timer?
    @State private var didLongPress = false
    @GestureState private var isPressing = false

    var body: some View {
        HStack(spacing: 4) {
            bpmButton(delta: -5)
            bpmButton(delta: -1)
            bpmButton(delta: +1)
            bpmButton(delta: +5)
        }
        .lockedStyle(state.isLocked)
        .onChange(of: isPressing) { _, pressing in
            if pressing {
                didLongPress = false
            } else {
                stopHold()
                resetLongPressAfterRelease()
            }
        }
        .onChange(of: state.isLocked) { _, locked in
            guard locked else { return }
            stopHold()
            resetLongPressAfterRelease()
        }
        .onDisappear {
            stopHold()
            didLongPress = false
        }
    }

    @ViewBuilder
    private func bpmButton(delta: Int) -> some View {
        Button {
            stopHold()
            if didLongPress {
                didLongPress = false
                return
            }
            guard !state.isLocked else { return }
            state.adjustBpm(delta: delta)
            HapticManager.tap()
        } label: {
            Text(delta > 0 ? "+\(delta)" : "\(delta)")
                .font(.system(size: 16, weight: .medium))
                .foregroundColor(.textPrimary)
                .frame(maxWidth: .infinity, minHeight: 56)
                .background(
                    RoundedRectangle(cornerRadius: 8)
                        .stroke(state.accentColor, lineWidth: 1)
                        .background(Color.controlBg.cornerRadius(8))
                )
        }
        .simultaneousGesture(
            LongPressGesture(minimumDuration: 0.4)
                .onEnded { _ in
                    guard !state.isLocked else { return }
                    didLongPress = true
                    startHold(delta: delta)
                }
        )
        .simultaneousGesture(
            DragGesture(minimumDistance: 0)
                .onChanged { value in
                    if abs(value.translation.width) > 20 || abs(value.translation.height) > 20 {
                        stopHold()
                    }
                }
                .updating($isPressing) { _, pressing, _ in
                    pressing = true
                }
                .onEnded { _ in
                    stopHold()
                }
        )
    }

    // MARK: -

    private func startHold(delta: Int) {
        stopHold()
        guard !state.isLocked else { return }
        state.adjustBpm(delta: delta)
        let timer = Timer(timeInterval: 0.1, repeats: true) { _ in
            guard !state.isLocked else {
                stopHold()
                return
            }
            state.adjustBpm(delta: delta)
        }
        holdTimer = timer
        RunLoop.main.add(timer, forMode: .common)
    }

    private func stopHold() {
        holdTimer?.invalidate()
        holdTimer = nil
    }

    private func resetLongPressAfterRelease() {
        DispatchQueue.main.async {
            didLongPress = false
        }
    }
}
