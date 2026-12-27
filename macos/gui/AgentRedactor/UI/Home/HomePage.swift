import SwiftUI

/// Proxy tab content: Proxy card first (above the fold), then collapsible
/// QuickStart instructions (choice persisted in settings.ui), then Prompt card.
struct HomePage: View {
    @EnvironmentObject var appState: AppState

    var body: some View {
        VStack(spacing: 16) {
            if let profile = appState.selectedProfile {
                ProfileEditorCard(profile: profile)
                QuickStartCard()
                PromptCard(profile: profile)
            } else {
                SelectProfileHint()
            }
        }
    }
}

struct QuickStartCard: View {
    @EnvironmentObject var appState: AppState

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            Button {
                Task { await appState.setQuickStartExpanded(!appState.quickStartExpanded) }
            } label: {
                HStack(spacing: 8) {
                    Image(systemName: appState.quickStartExpanded ? "chevron.down" : "chevron.right")
                        .font(.caption)
                        .foregroundStyle(.secondary)
                    LocText("HomePage_QuickStart_Title.Text")
                        .font(.headline)
                    Spacer()
                }
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityIdentifier("quickstart.toggle")

            if appState.quickStartExpanded {
                VStack(alignment: .leading, spacing: 8) {
                    HintText(key: "HomePage_QuickStart_Step1.Text")
                    HintText(key: "HomePage_QuickStart_Step2.Text")
                    HintText(key: "HomePage_QuickStart_Step3.Text")
                }
                .padding(.top, 10)
            }
        }
        .padding(16)
        .background(
            RoundedRectangle(cornerRadius: 10)
                .fill(Color(nsColor: .controlBackgroundColor))
                .shadow(color: .black.opacity(0.08), radius: 2, y: 1)
        )
    }
}
