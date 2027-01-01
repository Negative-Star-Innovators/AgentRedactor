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
                        appState.promptDraftText = newValue
                        appState.promptDraftProfileID = profile.id
                        appState.promptDraftDirty = true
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
                        discardDraft()
                    } label: {
                        LocText("Common_Discard")
                    }
                    .disabled(saving || !dirty)
                    .accessibilityIdentifier("prompt.discard")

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
        if appState.promptDraftProfileID == profile.id, let saved = appState.promptDraftText {
            draftText = saved
            dirty = saved != profile.effectivePrompt
        } else {
            draftText = profile.effectivePrompt
            dirty = false
            appState.promptDraftProfileID = profile.id
            appState.promptDraftText = draftText
        }
        appState.promptDraftDirty = dirty
        errorMessage = nil
    }

    private func discardDraft() {
        draftText = profile.effectivePrompt
        dirty = false
        appState.promptDraftText = draftText
        appState.promptDraftDirty = false
        errorMessage = nil
    }

    @MainActor
    private func saveEnabled(_ newValue: Bool) async {
        saving = true
        let result = await appState.savePromptFields(id: profile.id, body: ["promptEnabled": newValue])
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
        let result = await appState.savePromptFields(id: profile.id, body: ["promptCustom": draftText])
        saving = false
        switch result {
        case .success:
            dirty = false
            appState.promptDraftDirty = false
            appState.promptDraftText = draftText
            appState.promptDraftProfileID = profile.id
            errorMessage = nil
        case .failure(let error):
            errorMessage = LocString("Prompt_SaveError.Text") + " " + error.surfacedMessage
        }
    }

    @MainActor
    private func resetToDefault() async {
        saving = true
        let result = await appState.savePromptFields(id: profile.id, body: ["promptCustom": ""])
        saving = false
        switch result {
        case .success:
            if let fresh = appState.profiles.first(where: { $0.id == profile.id }) {
                draftText = fresh.effectivePrompt
            }
            dirty = false
            appState.promptDraftText = draftText
            appState.promptDraftProfileID = profile.id
            appState.promptDraftDirty = false
            errorMessage = nil
        case .failure(let error):
            errorMessage = LocString("Prompt_SaveError.Text") + " " + error.surfacedMessage
        }
    }
}
