import SwiftUI

/// Global Settings view shown in the detail pane when opened from the sidebar
/// Settings button. Privacy Policy sits near the top for App Store rule
/// 5.1.1(i) easy access (and is present in App Store Connect metadata).
struct SettingsPage: View {
    @EnvironmentObject var appState: AppState
    @ObservedObject private var loc = LocalizationManager.shared
    var onBack: (() -> Void)? = nil

    var body: some View {
        VStack(spacing: 16) {
            HStack(spacing: 10) {
                Button {
                    onBack?()
                } label: {
                    Label {
                        LocText("SettingsPage_BackButton.Content")
                    } icon: {
                        Image(systemName: "chevron.left")
                    }
                }
                .buttonStyle(.borderless)
                .accessibilityIdentifier("settings.back")
                LocText("SettingsPage_Title.Text")
                    .font(.title2)
                    .fontWeight(.bold)
                    .accessibilityIdentifier("settings.title")
                Spacer()
            }
            Link(destination: URL(string: "https://agentredactor.negativestarinnovators.com/privacy.html")!) {
                LocText("MacSettings_PrivacyPolicy")
            }
            .accessibilityIdentifier("settings.privacy-policy")
            .frame(maxWidth: .infinity, alignment: .leading)
            LanguageCard()
            StartOnLoginCard()
            MasterPasswordCard()
            LogsCard()
            UpdatesCard()
        }
    }
}

// MARK: - Language

private struct LanguageCard: View {
    @EnvironmentObject var appState: AppState
    @ObservedObject private var loc = LocalizationManager.shared

    /// Effective engine tag; an unrecognized value maps to System default
    /// (the engine always reports the OS-resolved effective tag, so this is
    /// normally a supported tag already).
    private var selectedTag: String {
        let tag = appState.settings.appLanguage
        return isSupportedLanguage(tag) ? tag : ""
    }

    var body: some View {
        Card("TrayMenu_Language") {
            Picker(selection: Binding(
                get: { selectedTag },
                set: { newTag in
                    // Apply immediately so the UI switches without waiting for
                    // the settings-poll round-trip; the poll reconciles.
                    LocalizationManager.shared.apply(languageTag: newTag)
                    Task {
                        _ = await appState.putSetting(key: "appLanguage", value: newTag)
                    }
                }
            )) {
                LocText("SettingsPage_Language_SystemDefault").tag("")
                ForEach(kSupportedLanguages, id: \.tag) { language in
                    Text(language.nativeName).tag(language.tag)
                }
            } label: {
                EmptyView()
            }
            .labelsHidden()
            .pickerStyle(.menu)
            .frame(maxWidth: 260, alignment: .leading)
            .accessibilityIdentifier("settings.language")
        }
    }
}

// MARK: - Start on login

private struct StartOnLoginCard: View {
    @EnvironmentObject var appState: AppState
    @State private var serviceError: String?

    var body: some View {
        Card {
            VStack(alignment: .leading, spacing: 8) {
                Toggle(isOn: Binding(
                    get: { appState.startOnBootEffective },
                    set: { newValue in
                        // Instant: AppState publishes the override now and
                        // serializes the engine write; the override holds
                        // until the poll confirms (no bounce).
                        Task {
                            switch await appState.setStartOnBootFromUserAction(newValue) {
                            case .success:
                                break
                            case .failure(let error):
                                serviceError = error.surfacedMessage
                            }
                        }
                    }
                )) {
                    LocText("TrayMenu_StartOnBoot")
                }
                .toggleStyle(.checkbox)
                if let serviceError {
                    Text(serviceError)
                        .font(.callout)
                        .foregroundStyle(.red)
                }
            }
        }
    }

}

// MARK: - Updates

/// Always shown: non-Store builds get the Check for updates button; App Store
/// builds show a store-managed note with no button (Windows MSIX parity).
private struct UpdatesCard: View {
    @EnvironmentObject var appState: AppState
    #if !APPSTORE
    @State private var checking = false
    @State private var alert: ErrorAlert?
    #endif

    private var versionText: String {
        LocFormat("SettingsPage_Updates_CurrentVersion",
                  (Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String) ?? "dev")
    }

    var body: some View {
        Card("SettingsPage_Updates_Header") {
            VStack(alignment: .leading, spacing: 10) {
                Text(versionText).foregroundStyle(.secondary)
                #if !APPSTORE
                Button {
                    Task { await check() }
                } label: {
                    if checking {
                        ProgressView()
                            .controlSize(.small)
                        Text(" ")
                        LocText("SettingsPage_Updates_Checking")
                    } else {
                        LocText("SettingsPage_Updates_CheckButton")
                    }
                }
                .disabled(checking)
                .accessibilityIdentifier("settings.check-updates")
                #else
                Text(LocString("MacSettings_UpdatesAppStoreManaged"))
                    .font(.callout)
                    .foregroundStyle(.secondary)
                    .accessibilityIdentifier("settings.store-managed")
                #endif
            }
        }
        #if !APPSTORE
        .alert(item: $alert) { item in
            Alert(
                title: Text(LocString(item.titleKey)),
                message: Text(item.message),
                dismissButton: .default(Text(LocString("Dialog_OKButton"))))
        }
        #endif
    }

    #if !APPSTORE
    private func check() async {
        checking = true
        defer { checking = false }
        switch await appState.checkForUpdatesFromSettings() {
        case .success(.upToDate):
            alert = ErrorAlert(titleKey: "SettingsPage_Updates_Header", message: LocString("SettingsPage_Updates_UpToDate"))
        case .success(.updateReady):
            break // the root view shows the restart-to-update prompt
        case .failure(let error):
            alert = ErrorAlert(titleKey: "SettingsPage_Updates_Header", message: error.surfacedMessage)
        }
    }
    #endif
}

// MARK: - Master password

struct MasterPasswordCard: View {
    @EnvironmentObject var appState: AppState
    @State private var alert: ErrorAlert?
    @State private var busy = false

    var body: some View {
        Card("SettingsPage_MasterPassword_Header.Header") {
            VStack(alignment: .leading, spacing: 8) {
                if appState.settings.masterPasswordEnabled {
                    Button(role: .destructive) {
                        Task { await disable() }
                    } label: {
                        LocText("Dialog_DisableButton")
                    }
                    .accessibilityIdentifier("settings.master-password.disable")
                } else {
                    Button {
                        Task { await enable() }
                    } label: {
                        LocText("Dialog_EnableButton")
                    }
                    .accessibilityIdentifier("settings.master-password.enable")
                }
            }
            .disabled(busy)
        }
        .alert(item: $alert) { item in
            Alert(
                title: Text(LocString(item.titleKey)),
                message: Text(item.message),
                dismissButton: .default(Text(LocString("Dialog_OKButton"))))
        }
    }

    private func enable() async {
        busy = true
        defer { busy = false }
        // Enabling does not require authentication; disabling and unlocking do.
        let secret = appState.generateProtectionSecret()
        if let storeError = appState.authGate.storeSecret(secret) {
            showError(LocString("MacPassword_EnableFailed") + " " + storeError)
            return
        }
        if case .failure(let error) = await appState.enableMasterPassword(secret: secret) {
            appState.authGate.deleteSecret()
            showError(LocString("MacPassword_EnableFailed") + " " + error.surfacedMessage)
        }
    }

    private func disable() async {
        busy = true
        defer { busy = false }
        switch await appState.unlockWithStoredPassword() {
        case .failure(let error):
            if !isCancellation(error) { showError(error.surfacedMessage) }
            return
        case .success:
            break
        }
        switch await appState.disableMasterPassword() {
        case .success:
            appState.authGate.deleteSecret()
        case .failure(let error):
            showError(error.surfacedMessage)
        }
    }

    private func isCancellation(_ error: Error) -> Bool {
        if let gateError = error as? AuthGateError, case .canceled = gateError {
            return true
        }
        return false
    }

    private func showError(_ message: String) {
        alert = ErrorAlert(
            titleKey: "SettingsPage_MasterPassword_Header.Header",
            message: message)
    }
}
