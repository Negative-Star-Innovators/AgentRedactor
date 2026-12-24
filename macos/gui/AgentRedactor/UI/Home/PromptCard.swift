import SwiftUI

/// Per-profile privacy prompt notice (bottom of HomePage). Default on; the
/// enabled checkbox saves immediately on click. Prompt text edits (default
/// pre-filled) save explicitly so in-progress edits are never overwritten by
/// the 1-second profile poll.
struct PromptCard: View {
    @EnvironmentObject var appState: AppState
    let profile: ApiKeyProfileModel

    @State private var promptEnabled: Bool = true
    @State private var draftText: String = ""
    @State private var dirty = false
    @State private var saving = false
    @State private var showResetConfirm = false
    @State private var errorMessage: String?

    var body: some View {
        Card("Prompt_Title.Text") {
            VStack(alignment: .leading, spacing: 10) {
                Toggle(isOn: Binding(
                    get: { promptEnabled },
                    set: { newValue in
                        promptEnabled = newValue
                        Task { await saveEnabled(newValue) }
                    }
                )) {
                    LocText("Prompt_EnableCheck.Content")
                }
                .toggleStyle(.checkbox)
                .accessibilityIdentifier("prompt.enabled")

                HintText(key: "Prompt_Hint.Text")

                TextEditor(text: Binding(
                    get: { draftText },
                    set: { newValue in
                        draftText = newValue
                        dirty = true
                    }
                ))
                .font(.body)
                .frame(minHeight: 150, maxHeight: 320)
                .accessibilityIdentifier("prompt.editor")

                if let errorMessage {
                    Text(errorMessage)
                        .font(.callout)
                        .foregroundStyle(.red)
                        .accessibilityIdentifier("prompt.error")
                }

                HStack(spacing: 12) {
                    Button {
                        Task { await save() }
                    } label: {
                        LocText("Prompt_SaveButton.Content")
                    }
                    .disabled(saving)
                    .accessibilityIdentifier("prompt.save")

                    Button {
                        showResetConfirm = true
                    } label: {
                        LocText("Prompt_ResetToDefault")
                    }
                    .disabled(saving)
                    .accessibilityIdentifier("prompt.reset")

                    Spacer()
                }
            }
        }
        .onAppear { loadFromProfile() }
        .onChange(of: profile.id) { _, _ in loadFromProfile() }
        .onChange(of: profile.effectivePrompt) { _, _ in
            if !dirty { loadFromProfile() }
        }
        .onChange(of: profile.promptEnabled) { _, newValue in
            if !saving { promptEnabled = newValue }
        }
        .confirmationDialog(
            Text(LocString("Prompt_ResetTitle.Text")),
            isPresented: $showResetConfirm,
            titleVisibility: .visible
        ) {
            Button(LocString("Prompt_ResetToDefault")) {
                Task { await resetToDefault() }
            }
            Button(LocString("Dialog_CancelButton"), role: .cancel) {}
        } message: {
            LocText("Prompt_ResetMessage.Text")
        }
    }

    private func loadFromProfile() {
        promptEnabled = profile.promptEnabled
        draftText = profile.effectivePrompt
        dirty = false
        errorMessage = nil
    }

    @MainActor
    private func saveEnabled(_ newValue: Bool) async {
        saving = true
        var updated = profile
        updated.promptEnabled = newValue
        let result = await appState.saveProfile(updated)
        saving = false
        switch result {
        case .success:
            if !dirty { errorMessage = nil }
        case .failure(let error):
            promptEnabled = profile.promptEnabled
            errorMessage = LocString("Prompt_SaveError.Text") + " " + error.surfacedMessage
        }
    }

    @MainActor
    private func save() async {
        let trimmed = draftText.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else {
            errorMessage = LocString("Prompt_EmptyError.Text")
            return
        }
        saving = true
        var updated = profile
        updated.promptEnabled = promptEnabled
        updated.promptCustom = draftText
        updated.effectivePrompt = draftText
        let result = await appState.saveProfile(updated)
        saving = false
        switch result {
        case .success:
            dirty = false
            errorMessage = nil
            if let fresh = appState.profiles.first(where: { $0.id == profile.id }) {
                draftText = fresh.effectivePrompt
            }
        case .failure(let error):
            errorMessage = LocString("Prompt_SaveError.Text") + " " + error.surfacedMessage
        }
    }

    @MainActor
    private func resetToDefault() async {
        saving = true
        var updated = profile
        updated.promptCustom = ""
        let result = await appState.saveProfile(updated)
        saving = false
        switch result {
        case .success:
            if let fresh = appState.profiles.first(where: { $0.id == profile.id }) {
                draftText = fresh.effectivePrompt
            }
            dirty = false
            errorMessage = nil
        case .failure(let error):
            errorMessage = LocString("Prompt_SaveError.Text") + " " + error.surfacedMessage
        }
    }
}
