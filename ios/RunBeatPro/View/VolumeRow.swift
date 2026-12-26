import SwiftUI

struct VolumeRow: View {
    @Environment(AppState.self) private var state
    @State private var volumeBeforeDrag: Float?

    var body: some View {
        HStack(spacing: 8) {
            Text(state.localized("label_volume"))
                .font(.system(size: 13))
                .foregroundColor(.textSecondary)
                .frame(width: 56, alignment: .leading)

            Slider(
                value: Binding(
                    get: { Double(state.tickVolume) },
                    set: { state.tickVolume = Float($0) }
                ),
                in: 0...1.0,
                onEditingChanged: { editing in
                    if editing {
                        volumeBeforeDrag = state.tickVolume
                    } else if let before = volumeBeforeDrag, before != state.tickVolume {
                        state.logVolumeCommitted()
                    }
                }
            )
            .tint(state.accentColor)
            .lockedStyle(state.isLocked)

            Button {
                state.cycleGain()
                HapticManager.lightTap()
            } label: {
                Text(state.gainLabel)
                    .font(.system(size: 14, weight: .medium))
                    .foregroundColor(state.accentColor)
                    .frame(width: 52, height: 52)
                    .background(
                        RoundedRectangle(cornerRadius: 8)
                            .stroke(state.accentColor, lineWidth: 1)
                            .background(Color.controlBg.cornerRadius(8))
                    )
            }
            .lockedStyle(state.isLocked)
        }
    }
}
