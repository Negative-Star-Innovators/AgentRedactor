import SwiftUI

/// Persistent top-tab shell: Proxy, Rules, AI Detection, Activity on the left
/// of the top bar, Settings (top-right tab) and Report a problem (top-right
/// button opening the report sheet) on the right. A compact profile rail stays
/// below the top bar on every tab. Top bar sits inside the root view so the lock
/// overlay covers it along with the rail and content. Selected tab and form
/// drafts live on AppState so language changes (.id(loc.effectiveTag)) keep them.
struct RootView: View {
    @EnvironmentObject var appState: AppState
    @ObservedObject private var loc = LocalizationManager.shared
    #if !APPSTORE
    @State private var updateApplyError: ErrorAlert?
    #endif
    @State private var profilePendingRemoval: ApiKeyProfileModel?
    @State private var showSupportReport = false
    @State private var pendingSwitchID: String? = nil
    @State private var draftSaveError: ErrorAlert?


    var body: some View {
        VStack(spacing: 0) {
            topBar
            Divider()
            HStack(spacing: 0) {
                profileRail
                Divider()
                contentPane
            }
        }
        .frame(minWidth: 860, minHeight: 560)
        .overlay {
            if appState.isLocked {
                LockOverlayView()
                    .transition(.opacity)
            }
        }
        .overlay {
            if appState.status.modelDownloadRequired {
                ZStack {
                    Color.black.opacity(0.5)
                        .ignoresSafeArea()
                    ModelDownloadSheet()
                        .padding(.horizontal, 32)
                        .padding(.vertical, 30)
                        .frame(width: 460)
                        .background(
                            RoundedRectangle(cornerRadius: 14)
                                .fill(Color(nsColor: .windowBackgroundColor))
                                .shadow(color: .black.opacity(0.4), radius: 20, y: 8)
                        )
                }
                .transition(.opacity)
            }
        }
        .alert(item: rootAlertBinding) { alert in
            switch alert {
            case .removeProfile(let profile):
                return Alert(
                    title: Text(LocString("Dialog_RemoveProfile_Title")),
                    message: Text(LocString("Dialog_RemoveProfile_Message")),
                    primaryButton: .destructive(Text(LocString("Dialog_RemoveProfile_Title"))) {
                        Task { await appState.removeProfile(id: profile.id) }
                    },
                    secondaryButton: .cancel(Text(LocString("Dialog_CancelButton"))))
            #if !APPSTORE
            case .updateAvailable(let info):
                return Alert(
                    title: Text(LocString("UpdateAvailable_Title")),
                    message: Text(updatePromptMessage(info)),
                    primaryButton: .default(Text(LocString("Dialog_RestartNowButton"))) {
                        Task {
                            if let error = await appState.applyStagedUpdateAndRestart() {
                                updateApplyError = ErrorAlert(
                                    titleKey: "Dialog_Error_Title",
                                    message: error.surfacedMessage)
                            }
                        }
                    },
                    secondaryButton: .cancel(Text(LocString("Dialog_RestartLaterButton"))))
            case .updateApplyError(let item):
                return Alert(
                    title: Text(LocString(item.titleKey)),
                    message: Text(item.message),
                    dismissButton: .default(Text(LocString("Dialog_OKButton"))))
            #endif
            case .draftSaveError(let item):
                return Alert(
                    title: Text(LocString(item.titleKey)),
                    message: Text(item.message),
                    dismissButton: .default(Text(LocString("Dialog_OKButton"))))
            }
        }
        .sheet(isPresented: $showSupportReport) {
            SupportReportView()
                .environmentObject(appState)
        }
        .id(loc.effectiveTag)
        .environment(\.layoutDirection, loc.layoutDirection)
    }

    private var topBar: some View {
        HStack(spacing: 8) {
            topTabButton(tab: .proxy, label: LocString("Tab_Proxy"), identifier: "tab.proxy")
            topTabButton(tab: .rules, label: LocString("Tab_Rules"), identifier: "tab.rules")
            topTabButton(tab: .aiDetection, label: LocString("Tab_AIDetection"), identifier: "tab.ai")
            topTabButton(tab: .test, label: LocString("Tab_Test"), identifier: "tab.test")
            topTabButton(tab: .activity, label: LocString("Tab_Activity"), identifier: "tab.activity")
            Spacer(minLength: 12)
            topTabButton(tab: .settings, label: LocString("SettingsPage_Title.Text"), identifier: "settings.open")
            Button {
                showSupportReport = true
            } label: {
                Text(LocString("SupportReport_Button.Content"))
                    .lineLimit(1)
            }
            .buttonStyle(.bordered)
            .accessibilityIdentifier("support.report")
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 10)
        .background(Color(nsColor: .windowBackgroundColor))
    }

    private func topTabButton(tab: MainTab, label: String, identifier: String) -> some View {
        let selected = appState.selectedTab == tab
        return Button {
            appState.selectedTab = tab
        } label: {
            Text(label)
                .fontWeight(selected ? .semibold : .regular)
                .lineLimit(1)
                .padding(.horizontal, 12)
                .padding(.vertical, 5)
                .frame(maxWidth: .infinity)
                .background(
                    RoundedRectangle(cornerRadius: 6)
                        .fill(selected ? Color.accentColor.opacity(0.18) : Color(nsColor: .controlBackgroundColor))
                )
                .overlay(
                    RoundedRectangle(cornerRadius: 6)
                        .stroke(selected ? Color.accentColor : Color.clear, lineWidth: 1)
                )
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityIdentifier(identifier)
        .accessibilityValue(selected ? "selected" : "unselected")
    }

    private var profileRail: some View {
        VStack(spacing: 0) {
            HStack {
                LocText("HomePage_ProfilesHeader.Text")
                Spacer()
                Button {
                    if let id = appState.selectedProfileID,
                       let p = appState.profiles.first(where: { $0.id == id }) {
                        profilePendingRemoval = p
                    }
                } label: {
                    Image(systemName: "minus")
                        .font(.system(size: 12, weight: .semibold))
                        .frame(width: 18, height: 18)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.borderless)
                .disabled(appState.selectedProfileID == nil)
                .help(LocString("Dialog_RemoveProfile_Title"))
                .accessibilityIdentifier("profiles.remove")
                Button {
                    Task { await appState.addProfile() }
                } label: {
                    Image(systemName: "plus")
                        .font(.system(size: 12, weight: .semibold))
                        .frame(width: 18, height: 18)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.borderless)
                .help(LocString("MacProfiles_AddProfile"))
                .accessibilityIdentifier("profiles.add")
            }
            .accessibilityElement(children: .contain)
            .padding(12)
            List {
                SidebarProfileList(
                    profilePendingRemoval: $profilePendingRemoval,
                    onRequestSelect: requestProfileSelection)
            }
            .listStyle(.sidebar)
        }
        .frame(width: 190)
        .confirmationDialog(
            Text(LocString("Profile_UnsavedChangesTitle")),
            isPresented: Binding(
                get: { pendingSwitchID != nil },
                set: { shown in if !shown { pendingSwitchID = nil } }),
            titleVisibility: .visible
        ) {
            Button(LocString("Common_Save")) {
                guard let target = pendingSwitchID else { return }
                Task {
                    let result = await appState.saveAllDirtyDrafts()
                    switch result {
                    case .success:
                        appState.discardAllDrafts()
                        pendingSwitchID = nil
                        appState.selectProfile(id: target)
                    case .failure(let error):
                        draftSaveError = ErrorAlert(titleKey: "Dialog_Error_Title", message: error.surfacedMessage)
                    }
                }
            }
            Button(LocString("Common_Discard"), role: .destructive) {
                guard let target = pendingSwitchID else { return }
                appState.discardAllDrafts()
                pendingSwitchID = nil
                appState.selectProfile(id: target)
            }
            Button(LocString("Dialog_CancelButton"), role: .cancel) {
                pendingSwitchID = nil
            }
        } message: {
            LocText("Profile_UnsavedChangesMessage")
        }
    }

    private func requestProfileSelection(_ id: String) {
        guard id != appState.selectedProfileID else { return }
        if appState.proxyDraftDirty || appState.promptDraftDirty {
            pendingSwitchID = id
        } else {
            appState.selectProfile(id: id)
        }
    }

    private var contentPane: some View {
        ScrollView {
            VStack(spacing: 16) {
                if appState.connectionLost {
                    HStack(spacing: 6) {
                        Image(systemName: "exclamationmark.triangle")
                        LocText("MacEngine_NotRunning")
                    }
                    .font(.callout)
                    .foregroundStyle(.secondary)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(.horizontal, 4)
                }
                switch appState.selectedTab {
                case .proxy:
                    HomePage()
                case .rules:
                    RulesView()
                case .aiDetection:
                    if appState.selectedProfile != nil {
                        DetectionCard()
                    } else {
                        SelectProfileHint()
                    }
                case .test:
                    if appState.selectedProfile != nil {
                        TestView()
                    } else {
                        SelectProfileHint()
                    }
                case .activity:
                    if appState.selectedProfile != nil {
                        StatisticsCard()
                        MatchesCard()
                    } else {
                        SelectProfileHint()
                    }
                case .settings:
                    SettingsPage()
                }
            }
            .padding(20)
            .frame(maxWidth: .infinity, alignment: .topLeading)
        }
    }

    private enum RootAlert: Identifiable {
        case removeProfile(ApiKeyProfileModel)
        #if !APPSTORE
        case updateAvailable(UpdateReleaseInfo)
        case updateApplyError(ErrorAlert)
        #endif
        case draftSaveError(ErrorAlert)

        var id: String {
            switch self {
            case .removeProfile(let profile): return "remove-\(profile.id)"
            #if !APPSTORE
            case .updateAvailable(let info): return "update-\(info.id)"
            case .updateApplyError(let item): return "update-error-\(item.id.uuidString)"
            #endif
            case .draftSaveError(let item): return "draft-error-\(item.id.uuidString)"
            }
        }
    }

    private var rootAlertBinding: Binding<RootAlert?> {
        Binding(
            get: {
                if let profile = profilePendingRemoval { return .removeProfile(profile) }
                #if !APPSTORE
                if let info = appState.updatePrompt { return .updateAvailable(info) }
                if let item = updateApplyError { return .updateApplyError(item) }
                #endif
                if let item = draftSaveError { return .draftSaveError(item) }
                return nil
            },
            set: { newValue in
                if newValue == nil {
                    profilePendingRemoval = nil
                    #if !APPSTORE
                    if appState.updatePrompt != nil { appState.dismissUpdatePrompt() }
                    updateApplyError = nil
                    #endif
                    draftSaveError = nil
                }
            })
    }

    #if !APPSTORE
    private func updatePromptMessage(_ info: UpdateReleaseInfo) -> String {
        var message = LocFormat("UpdateAvailable_Message", info.version)
        if let notes = info.notesMarkdown, !notes.isEmpty {
            message += "\n\n" + notes
        }
        return message
    }
    #endif
}

/// Profile switcher in the compact left rail.
struct SidebarProfileList: View {
    @EnvironmentObject var appState: AppState
    @Binding var profilePendingRemoval: ApiKeyProfileModel?
    var onRequestSelect: (String) -> Void

    var body: some View {
        ForEach(appState.profiles) { profile in
            HStack(spacing: 6) {
                Image(systemName: profile.proxyRunning ? "circle.fill" : "circle")
                    .font(.system(size: 8))
                    .foregroundStyle(profile.proxyRunning ? .green : .secondary)
                Text(profile.alias.isEmpty ? LocString("Profile_Unnamed") : profile.alias)
                    .lineLimit(1)
                Spacer()
            }
            .contentShape(Rectangle())
            .onTapGesture {
                onRequestSelect(profile.id)
            }
            .listRowBackground(
                Group {
                    if appState.selectedProfileID == profile.id {
                        Color.accentColor.opacity(0.15)
                    }
                }
            )
            .contextMenu {
                Button(LocString("Dialog_RemoveProfile_Title"), role: .destructive) {
                    profilePendingRemoval = profile
                }
            }
        }
    }
}
