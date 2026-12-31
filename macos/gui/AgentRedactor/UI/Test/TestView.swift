import SwiftUI

/// Top-level Test tab: shared input/output workbench with a 3-mode selector
/// (Rules only / Model only / Rules + Model). Switching modes keeps the input
/// text but clears previous results so stale output is never mistaken for the
/// new mode's result. Switching profiles also clears results. Clear resets all.
struct TestView: View {
    @EnvironmentObject var appState: AppState

    @State private var mode = 0
    @State private var testInput = ""
    @State private var testOutput = ""
    @State private var testSummary = ""
    @State private var testRunning = false

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            HStack(spacing: 8) {
                modeButton(0, label: LocString("Test_ModeRules"), identifier: "test.mode.rules")
                modeButton(1, label: LocString("Test_ModeModel"), identifier: "test.mode.model")
                modeButton(2, label: LocString("Test_ModeAll"), identifier: "test.mode.all")
                Spacer(minLength: 8)
                if let profile = appState.selectedProfile {
                    Text(LocFormat("Rules_ScopeFormat", profile.alias))
                        .font(.caption)
                        .foregroundStyle(.secondary)
                        .lineLimit(2)
                }
            }

            Card("Test_PanelTitle") {
                TextEditor(text: $testInput)
                    .font(.system(.body, design: .monospaced))
                    .frame(minHeight: 90, maxHeight: 180)
                    .overlay(RoundedRectangle(cornerRadius: 4).stroke(Color.secondary.opacity(0.25)))
                    .accessibilityIdentifier("rules.test.input")
                HStack(spacing: 12) {
                    Spacer()
                    Button(LocString("HomePage_Statistics_ClearButton.Content")) {
                        testInput = ""
                        testOutput = ""
                        testSummary = ""
                    }
                    .accessibilityIdentifier("rules.test.clear")
                    Button(LocString("Test_RunButton")) {
                        runTest()
                    }
                    .buttonStyle(.borderedProminent)
                    .disabled(testRunning)
                    .accessibilityIdentifier("rules.test.run")
                }
                TextEditor(text: .constant(testOutput))
                    .font(.system(.body, design: .monospaced))
                    .frame(minHeight: 120, maxHeight: 240)
                    .accessibilityIdentifier("rules.test.output")
                Text(testSummary)
                    .font(.callout)
                    .foregroundStyle(.secondary)
                    .textSelection(.enabled)
                    .accessibilityIdentifier("rules.test.summary")
            }
        }
        .frame(maxWidth: .infinity, alignment: .topLeading)
        .onChange(of: appState.selectedProfileID) { _, _ in
            testOutput = ""
            testSummary = ""
        }
    }

    private func modeButton(_ value: Int, label: String, identifier: String) -> some View {
        let selected = mode == value
        return Button {
            if mode != value {
                mode = value
                testOutput = ""
                testSummary = ""
            }
        } label: {
            Text(label)
                .fontWeight(selected ? .semibold : .regular)
                .lineLimit(1)
                .padding(.horizontal, 10)
                .padding(.vertical, 5)
                .background(
                    RoundedRectangle(cornerRadius: 6)
                        .fill(selected ? Color.accentColor.opacity(0.2) : Color.clear)
                )
                .overlay(
                    RoundedRectangle(cornerRadius: 6)
                        .stroke(selected ? Color.accentColor : Color.secondary.opacity(0.25), lineWidth: 1)
                )
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityIdentifier(identifier)
        .accessibilityValue(selected ? "selected" : "unselected")
    }

    private func runTest() {
        testRunning = true
        let input = testInput
        let includeRules = mode != 1
        let includeAI = mode != 0
        Task {
            defer { testRunning = false }
            switch await appState.testRedaction(text: input, includeRules: includeRules, includeAI: includeAI) {
            case .success(let summary):
                testOutput = summary.redactedText
                testSummary = summary.detailLines.joined(separator: "\n")
            case .failure(let error):
                testSummary = error.surfacedMessage
            }
        }
    }
}
