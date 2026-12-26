import SwiftUI

struct ThemePickerSheet: View {
    @Environment(AppState.self) private var state
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        let names = state.currentLanguage == "zh" ? AppState.ACCENT_NAMES_ZH : AppState.ACCENT_NAMES_EN

        NavigationStack {
            List(Array(zip(AppState.ACCENT_COLORS, names).enumerated()), id: \.offset) { index, pair in
                let (color, name) = pair
                Button {
                    state.accentColorIndex = index
                    dismiss()
                } label: {
                    HStack(spacing: 16) {
                        Circle()
                            .fill(color)
                            .frame(width: 24, height: 24)

                        Text(name)
                            .font(.system(size: 16))
                            .foregroundColor(
                                index == state.accentColorIndex ? color : .pickerUnselectedText
                            )

                        Spacer()

                        if index == state.accentColorIndex {
                            Image(systemName: "checkmark")
                                .foregroundColor(color)
                        }
                    }
                    .padding(.vertical, 4)
                }
            }
            .navigationTitle(state.localized("dialog_theme_title"))
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button(state.localized("btn_cancel")) { dismiss() }
                }
            }
        }
        .presentationDetents([.medium])
    }
}
