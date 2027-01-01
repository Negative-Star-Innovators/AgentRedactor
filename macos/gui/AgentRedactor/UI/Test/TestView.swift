import SwiftUI
import AppKit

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
            Card(nil) {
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

                ZStack(alignment: .topLeading) {
                    TextEditor(text: $testInput)
                        .font(.system(size: 13, design: .monospaced))
                        .frame(minHeight: 80, maxHeight: 170)
                        .scrollContentBackground(.hidden)
                        .padding(2)
                        .accessibilityIdentifier("rules.test.input")
                    if testInput.isEmpty {
                        Text(LocString("Test_InputPlaceholder"))
                            .font(.system(size: 13, design: .monospaced))
                            .foregroundStyle(.secondary)
                            .padding(8)
                            .allowsHitTesting(false)
                    }
                }
                .background(
                    RoundedRectangle(cornerRadius: 4)
                        .fill(Color(nsColor: .textBackgroundColor))
                )
                .overlay(RoundedRectangle(cornerRadius: 4).stroke(Color.secondary.opacity(0.25)))

                HStack(spacing: 12) {
                    Button(LocString("Test_RunButton")) {
                        runTest()
                    }
                    .buttonStyle(.borderedProminent)
                    .disabled(testRunning)
                    .accessibilityIdentifier("rules.test.run")
                    Button(LocString("HomePage_CopyButton.Content")) {
                        NSPasteboard.general.clearContents()
                        NSPasteboard.general.setString(testOutput, forType: .string)
                    }
                    .accessibilityIdentifier("rules.test.copy")
                    Button(LocString("HomePage_Statistics_ClearButton.Content")) {
                        testInput = ""
                        testOutput = ""
                        testSummary = ""
                    }
                    .accessibilityIdentifier("rules.test.clear")
                    Spacer()
                }

                ZStack(alignment: .topLeading) {
                    TextEditor(text: .constant(testOutput))
                        .font(.system(size: 13, design: .monospaced))
                        .frame(minHeight: 120, maxHeight: 260)
                        .scrollContentBackground(.hidden)
                        .padding(2)
                        .accessibilityIdentifier("rules.test.output")
                    if testOutput.isEmpty {
                        Text(LocString("Test_OutputPlaceholder"))
                            .font(.system(size: 13, design: .monospaced))
                            .foregroundStyle(.secondary)
                            .padding(8)
                            .allowsHitTesting(false)
                    }
                }
                .background(
                    RoundedRectangle(cornerRadius: 4)
                        .fill(Color(nsColor: .textBackgroundColor))
                )
                .overlay(RoundedRectangle(cornerRadius: 4).stroke(Color.secondary.opacity(0.25)))

                Text(testSummary)
                    .font(.system(size: 12))
                    .frame(maxWidth: .infinity, alignment: .leading)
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
                .padding(.horizontal, 14)
                .padding(.vertical, 5)
                .background(
                    RoundedRectangle(cornerRadius: 6)
                        .fill(selected ? Color.accentColor.opacity(0.2) : Color(nsColor: .controlBackgroundColor))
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
