import SwiftUI

struct TimbrePickerSheet: View {
    @Environment(AppState.self) private var state
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        let names = state.currentLanguage == "zh" ? AppState.TIMBRE_NAMES_ZH : AppState.TIMBRE_NAMES_EN

        NavigationStack {
            List(Array(names.enumerated()), id: \.offset) { index, name in
                Button {
                    state.loadTimbre(at: index)
                    dismiss()
                } label: {
                    HStack {
                        Text(name)
                            .font(.system(size: 16))
                            .foregroundColor(
                                index == state.timbreIndex ? state.accentColor : .pickerUnselectedText
                            )

                        Spacer()

                        if index == state.timbreIndex {
                            Image(systemName: "checkmark")
                                .foregroundColor(state.accentColor)
                        }
                    }
                    .padding(.vertical, 4)
                }
            }
            .navigationTitle(state.localized("dialog_timbre_title"))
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
