import SwiftUI

/// The unified main page: cards for the profile selected in the sidebar
/// (proxy settings, AI detection, regex, keywords, statistics, and the
/// per-profile prompt notice at the bottom). Global logs and settings live
/// in the separate Settings view opened from the sidebar.
struct HomePage: View {
    @EnvironmentObject var appState: AppState

    var body: some View {
        VStack(spacing: 16) {
            QuickStartCard()
            if appState.selectedProfile != nil {
                ProfileEditorCard(profile: appState.selectedProfile!)
                DetectionPage()
                RegexPage()
                KeywordsPage()
                StatisticsPage()
                PromptCard(profile: appState.selectedProfile!)
            } else if !appState.profiles.isEmpty {
                SelectProfileHint()
            }
        }
    }
}

struct QuickStartCard: View {
    var body: some View {
        Card("HomePage_QuickStart_Title.Text") {
            VStack(alignment: .leading, spacing: 8) {
                HintText(key: "HomePage_QuickStart_Step1.Text")
                HintText(key: "HomePage_QuickStart_Step2.Text")
                HintText(key: "HomePage_QuickStart_Step3.Text")
            }
        }
    }
}
