import SwiftUI
import AppKit

struct SupportReportView: View {
    @EnvironmentObject var appState: AppState
    @Environment(\.dismiss) private var dismiss
    @State private var email = ""
    @State private var problemDescription = ""
    @State private var includeLogs = true
    @State private var diagnostics: [SupportLogEntry] = []
    @State private var selectedIDs: Set<String> = []
    @State private var diagnosticsLoaded = false
    @State private var sending = false
    @State private var statusMessage = ""
    @State private var statusIsError = false
    @State private var reference = ""

    private var build: SupportBuildMetadata {
        SupportBuildMetadata.current(engineVersion: appState.status.engineVersion)
    }

    private var hasSelectedLogs: Bool {
        includeLogs && diagnostics.contains { selectedIDs.contains($0.id) }
    }

    private var canSend: Bool {
        !sending && (!problemDescription.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty || hasSelectedLogs)
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            if sending {
                sendingView
            } else if !reference.isEmpty {
                confirmationView
            } else {
            LocText("SupportReport_Title.Text")
                .font(.title2)
                .bold()
            LocText("SupportReport_Intro.Text")
                .font(.callout)
                .fixedSize(horizontal: false, vertical: true)
            HStack(spacing: 16) {
                Link(destination: URL(string: "https://agentredactor.negativestarinnovators.com/privacy")!) {
                    LocText("SupportReport_Privacy.Content")
                }
                Link("support@negativestarinnovators.com", destination: URL(string: "mailto:support@negativestarinnovators.com")!)
            }
            .font(.callout)

            ScrollView {
                VStack(alignment: .leading, spacing: 14) {
                    GroupBox {
                        Text(build.displayText)
                            .accessibilityLabel(build.displayText)
                            .font(.system(.caption, design: .monospaced))
                            .textSelection(.enabled)
                            .frame(maxWidth: .infinity, alignment: .leading)
                    } label: {
                        LocText("SupportReport_BuildHeader.Text")
                    }

                    VStack(alignment: .leading, spacing: 6) {
                        LocText("SupportReport_EmailLabel.Text")
                        TextField("you@example.com", text: $email)
                            .textFieldStyle(.roundedBorder)
                            .accessibilityIdentifier("supportReport.email")
                    }
                    VStack(alignment: .leading, spacing: 6) {
                        LocText("SupportReport_DescriptionLabel.Text")
                        TextEditor(text: $problemDescription)
                            .font(.body)
                            .frame(height: 110)
                            .border(Color.secondary.opacity(0.35))
                            .accessibilityIdentifier("supportReport.description")
                    }
                    Toggle(isOn: Binding(
                        get: { includeLogs },
                        set: { value in
                            includeLogs = value
                            if value && !diagnosticsLoaded { loadDiagnostics() }
                        })) {
                        LocText("SupportReport_IncludeLogs.Content")
                    }
                    .toggleStyle(.checkbox)
                    .accessibilityIdentifier("supportReport.includeLogs")
                    LocText("SupportReport_LogsHint.Text")
                        .font(.caption)
                        .foregroundStyle(.secondary)
                        .fixedSize(horizontal: false, vertical: true)

                    if includeLogs {
                        if diagnostics.isEmpty {
                            LocText("SupportReport_NoLogs.Text")
                                .font(.callout)
                                .foregroundStyle(.secondary)
                        } else {
                            Text(LocFormat("SupportReport_LogCount.Text", String(diagnostics.count)))
                                .font(.callout)
                            ScrollView {
                                VStack(alignment: .leading, spacing: 10) {
                                    ForEach(diagnostics) { entry in
                                        Toggle(isOn: Binding(
                                            get: { selectedIDs.contains(entry.id) },
                                            set: { selected in
                                                if selected {
                                                    selectedIDs.insert(entry.id)
                                                } else {
                                                    selectedIDs.remove(entry.id)
                                                }
                                            })) {
                                            VStack(alignment: .leading, spacing: 3) {
                                                Text("[\(entry.timestamp)] [\(entry.session)] \(entry.summary)")
                                                    .font(.system(.caption, design: .monospaced))
                                                    .textSelection(.enabled)
                                                if !entry.details.isEmpty {
                                                    Text(entry.details)
                                                        .font(.system(.caption, design: .monospaced))
                                                        .foregroundStyle(.secondary)
                                                        .textSelection(.enabled)
                                                }
                                            }
                                        }
                                        .toggleStyle(.checkbox)
                                        .accessibilityIdentifier("supportReport.log.\(entry.id)")
                                    }
                                }
                                .frame(maxWidth: .infinity, alignment: .leading)
                            }
                            .frame(maxHeight: 220)
                        }
                    }
                }
                .frame(maxWidth: .infinity, alignment: .leading)
            }

            if !statusMessage.isEmpty {
                Text(statusMessage)
                    .font(.callout)
                    .foregroundStyle(statusIsError ? Color.red : Color.secondary)
                    .fixedSize(horizontal: false, vertical: true)
                    .accessibilityIdentifier("supportReport.status")
            }

            HStack {
                Spacer()
                Button {
                    Task { await sendReport() }
                } label: {
                    LocText("SupportReport_SendButton.Content")
                }
                .disabled(!canSend)
                .accessibilityIdentifier("supportReport.send")
                Button(LocString("SupportReport_CancelButton.Content")) {
                    dismiss()
                }
                .accessibilityIdentifier("supportReport.cancel")
            }
            }
        }
        .padding(22)
        .frame(width: 700, height: 740)
        .onAppear {
            if includeLogs && !diagnosticsLoaded { loadDiagnostics() }
        }
        .onChange(of: problemDescription) { _, newValue in
            if newValue.count > 8000 { problemDescription = String(newValue.prefix(8000)) }
        }
    }

    private var sendingView: some View {
        VStack {
            Spacer()
            ProgressView {
                LocText("SupportReport_Sending.Text")
            }
            .accessibilityIdentifier("supportReport.status")
            Spacer()
        }
        .frame(maxWidth: .infinity)
    }

    private var confirmationView: some View {
        VStack(spacing: 20) {
            Spacer()
            Text(statusMessage)
                .multilineTextAlignment(.center)
                .fixedSize(horizontal: false, vertical: true)
                .frame(maxWidth: 540)
                .accessibilityIdentifier("supportReport.status")
            HStack(spacing: 14) {
                Text(LocFormat("SupportReport_ReferenceFormat.Text", reference))
                    .font(.system(.body, design: .monospaced))
                    .bold()
                    .textSelection(.enabled)
                    .accessibilityIdentifier("supportReport.reference")
                Button {
                    NSPasteboard.general.clearContents()
                    NSPasteboard.general.setString(reference, forType: .string)
                } label: {
                    LocString("SupportReport_CopyReference.Content")
                }
                .accessibilityIdentifier("supportReport.copyReference")
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 12)
            .background(Color.secondary.opacity(0.12), in: RoundedRectangle(cornerRadius: 8))
            Button(LocString("SupportReport_DoneButton.Content")) { dismiss() }
                .keyboardShortcut(.defaultAction)
                .frame(minWidth: 100)
                .accessibilityIdentifier("supportReport.cancel")
            Spacer()
        }
        .frame(maxWidth: .infinity)
    }

    private func loadDiagnostics() {
        diagnosticsLoaded = true
        Task {
            let entries = await appState.supportDiagnostics()
            diagnostics = entries
            selectedIDs = Set(entries.map(\.id))
        }
    }

    private func sendReport() async {
        let trimmedEmail = email.trimmingCharacters(in: .whitespacesAndNewlines)
        if !trimmedEmail.isEmpty,
           trimmedEmail.range(of: "^[^\\s@]+@[^\\s@]+\\.[^\\s@]+$", options: .regularExpression) == nil {
            statusMessage = LocString("SupportReport_EmailInvalid.Text")
            statusIsError = true
            return
        }
        let selectedLogs = includeLogs ? diagnostics.filter { selectedIDs.contains($0.id) } : []
        if problemDescription.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty && selectedLogs.isEmpty {
            statusMessage = LocString("SupportReport_SendValidation.Text")
            statusIsError = true
            return
        }
        var report: [String: Any] = [
            "schemaVersion": 1,
            "description": problemDescription,
            "build": build.json,
            "logs": selectedLogs.map(\.json),
        ]
        if !trimmedEmail.isEmpty { report["email"] = trimmedEmail }
        sending = true
        statusMessage = LocString("SupportReport_Sending.Text")
        statusIsError = false
        defer { sending = false }
        do {
            let receivedReference = try await SupportReportClient().submit(report)
            reference = receivedReference
            statusMessage = trimmedEmail.isEmpty
                ? LocString("SupportReport_SuccessWithoutEmail.Text")
                : LocFormat("SupportReport_SuccessWithEmail.Text", trimmedEmail)
            statusIsError = false
        } catch {
            statusMessage = LocFormat("SupportReport_Error.Text", error.localizedDescription)
            statusIsError = true
        }
    }
}
