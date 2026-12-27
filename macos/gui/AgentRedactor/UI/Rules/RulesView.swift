import SwiftUI
import AppKit
import UniformTypeIdentifiers

/// Rules tab: Packages / Allowlist / Test rules sub-tabs. Dry-run test rules
/// lives on its own third sub-tab pane with full-height input/output areas.
/// Thin SwiftUI client over AppState package/allowlist API
/// methods; rule/package toggles and text edits save immediately (debounced for
/// typing) without touching Proxy or AI card fields.
struct RulesView: View {
    @EnvironmentObject var appState: AppState

    @State private var subTab = 0
    @State private var searchText = ""
    @State private var newRuleIsKeyword = true
    @State private var addRuleExpanded = false
    @State private var newValue = ""
    @State private var newName = ""
    @State private var newCase = false
    @State private var newWhole = false
    @State private var newIgnoreCase = false

    @State private var allowIsKeyword = true
    @State private var allowValue = ""
    @State private var allowNote = ""
    @State private var allowCase = false
    @State private var allowWhole = true

    @State private var testInput = ""
    @State private var testIncludeAI = false
    @State private var testOutput = ""
    @State private var testSummary = ""
    @State private var testRunning = false

    @State private var errorAlert: ErrorAlert?
    @State private var confirmDeletePkg = false
    @State private var confirmResetPkg = false

    @State private var showPackageSheet = false
    @State private var packageSheetIsNew = true
    @State private var packageSheetName = ""
    @State private var packageSheetDesc = ""

    @State private var pendingImportData: Data?
    @State private var pendingImportPreview: PackageImportPreview?
    @State private var showImportConflict = false
    @State private var pendingBroadBody: [String: Any]?
    @State private var showBroadConfirm = false

    private var currentProfile: ApiKeyProfileModel? { appState.selectedProfile }

    var body: some View {
        VStack(spacing: 14) {
            HStack(spacing: 8) {
                subTabButton(index: 0, label: LocString("Rules_PackagesTab"), identifier: "rules.subtab.packages")
                subTabButton(index: 1, label: LocString("Rules_AllowlistTab"), identifier: "rules.subtab.allowlist")
                subTabButton(index: 2, label: LocString("Test_PanelTitle"), identifier: "rules.subtab.test")
                if let profile = currentProfile {
                    Text(LocFormat("Rules_ScopeFormat", profile.alias))
                        .font(.caption)
                        .foregroundStyle(.secondary)
                        .padding(.leading, 6)
                }
                Spacer()
                if subTab == 0 {
                    Button(LocString("Rules_NewPackageButton")) { openNewPackageSheet() }
                        .accessibilityIdentifier("packages.new")
                    Button(LocString("Rules_ImportButton")) { importClicked() }
                        .accessibilityIdentifier("packages.import")
                    Button(LocString("Rules_ExportButton")) { exportClicked() }
                        .disabled(appState.packageDetailMeta == nil)
                        .accessibilityIdentifier("packages.export")
                }
            }

            if subTab == 0 {
                packagesView
            } else if subTab == 1 {
                allowlistView
            } else {
                testRulesView
            }
        }
        .onAppear {
            Task {
                await appState.loadPackages(preserveSelection: true)
                await appState.loadAllowlist()
            }
        }
        .onChange(of: appState.selectedProfileID) { _, _ in
            Task {
                await appState.loadPackages(preserveSelection: true)
                await appState.loadAllowlist()
            }
        }
        .alert(item: $errorAlert) { alert in
            Alert(
                title: Text(LocString(alert.titleKey)),
                message: Text(alert.message),
                dismissButton: .default(Text(LocString("Dialog_OKButton"))))
        }
        .alert(LocString("Rules_DeletePackageConfirmTitle"), isPresented: $confirmDeletePkg) {
            Button(LocString("Rules_DeletePackageLabel"), role: .destructive) {
                if let id = appState.selectedPackageID {
                    Task { _ = await appState.deletePackage(id: id) }
                }
            }
            Button(LocString("Dialog_CancelButton"), role: .cancel) {}
        } message: {
            LocText("Rules_DeletePackageConfirmMessage")
        }
        .alert(LocString("Rules_ResetPackageConfirmTitle"), isPresented: $confirmResetPkg) {
            Button(LocString("Rules_ResetPackageConfirmTitle")) {
                if let id = appState.selectedPackageID {
                    Task { _ = await appState.resetPackage(id: id) }
                }
            }
            Button(LocString("Dialog_CancelButton"), role: .cancel) {}
        } message: {
            LocText("Rules_ResetPackageConfirmMessage")
        }
        .sheet(isPresented: $showPackageSheet) {
            packageEditorSheet
        }
        .confirmationDialog(
            Text(LocString("Rules_ImportDialogTitle")),
            isPresented: $showImportConflict,
            titleVisibility: .visible
        ) {
            Button(LocString("Rules_ImportAsNewOption")) {
                commitPendingImport(onConflict: "rename")
            }
            if pendingImportPreview?.conflict != "builtin" {
                Button(LocString("Rules_ImportReplaceOptionFormat").replacingOccurrences(
                    of: "{0}", with: pendingImportPreview?.existingName ?? ""), role: .destructive) {
                    commitPendingImport(onConflict: "replace")
                }
            }
            Button(LocString("Dialog_CancelButton"), role: .cancel) {}
        } message: {
            Text(LocString("Rules_ImportBuiltinNote"))
        }
        .alert(LocString("Allowlist_BroadTitle"), isPresented: $showBroadConfirm) {
            Button(LocString("Common_Yes"), role: .destructive) {
                if let body = pendingBroadBody {
                    Task { await performAllowAdd(body, confirm: true) }
                }
            }
            Button(LocString("Dialog_CancelButton"), role: .cancel) {}
        } message: {
            LocText("Allowlist_BroadMessage")
        }
    }

    private func subTabButton(index: Int, label: String, identifier: String) -> some View {
        let selected = subTab == index
        return Button {
            subTab = index
        } label: {
            Text(label)
                .fontWeight(selected ? .semibold : .regular)
                .padding(.horizontal, 12)
                .padding(.vertical, 5)
                .background(
                    RoundedRectangle(cornerRadius: 6)
                        .fill(selected ? Color.accentColor.opacity(0.18) : Color.clear)
                )
                .contentShape(Rectangle())
        }
        .buttonStyle(.bordered)
        .accessibilityIdentifier(identifier)
        .accessibilityValue(selected ? "selected" : "unselected")
    }

    // MARK: - Packages

    private var enabledMetas: [RulePackageMeta] {
        filteredMetas(appState.packagesOverview.filter { $0.enabledForProfile })
    }

    private var disabledMetas: [RulePackageMeta] {
        filteredMetas(appState.packagesOverview.filter { !$0.enabledForProfile })
    }

    private func filteredMetas(_ metas: [RulePackageMeta]) -> [RulePackageMeta] {
        let q = searchText.trimmingCharacters(in: .whitespaces).lowercased()
        guard !q.isEmpty else { return metas }
        return metas.filter { meta in
            meta.displayName.lowercased().contains(q) || meta.name.lowercased().contains(q)
                || meta.displayDescription.lowercased().contains(q)
        }
    }

    private var packagesView: some View {
        HStack(alignment: .top, spacing: 14) {
            VStack(spacing: 10) {
                Card("Rules_PackagesTab") {
                    TextField(LocString("Rules_SearchPlaceholder"), text: $searchText)
                        .textFieldStyle(.roundedBorder)
                        .accessibilityIdentifier("packages.search")
                    Text(LocFormat("Rules_EnabledGroupFormat", String(appState.packagesOverview.filter { $0.enabledForProfile }.count)))
                        .font(.caption)
                        .foregroundStyle(.secondary)
                    ForEach(enabledMetas) { meta in
                        packageRowButton(meta)
                    }
                    Button {
                        Task { await appState.setDisabledPackagesExpanded(!appState.disabledPackagesExpanded) }
                    } label: {
                        HStack(spacing: 6) {
                            Image(systemName: appState.disabledPackagesExpanded ? "chevron.down" : "chevron.right")
                                .font(.caption2)
                            Text(LocFormat("Rules_DisabledGroupFormat",
                                           String(appState.packagesOverview.filter { !$0.enabledForProfile }.count)))
                                .font(.callout)
                                .fontWeight(.medium)
                            Spacer()
                        }
                        .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    .accessibilityIdentifier("packages.disabled-group")
                    if appState.disabledPackagesExpanded {
                        ForEach(disabledMetas) { meta in
                            packageRowButton(meta)
                        }
                    }
                }
            }
            .frame(width: 255, alignment: .top)

            VStack(spacing: 14) {
                packageDetailHeader
                addRuleSection
                rulesListCard
            }
            .frame(maxWidth: .infinity, alignment: .top)
        }
    }

    private func packageRowButton(_ meta: RulePackageMeta) -> some View {
        let selected = appState.selectedPackageID == meta.id
        return Button {
            Task { await appState.selectPackage(id: meta.id) }
        } label: {
            VStack(alignment: .leading, spacing: 3) {
                Text(meta.displayName)
                    .font(.callout)
                    .fontWeight(selected ? .semibold : .regular)
                    .foregroundStyle(Color.primary)
                    .lineLimit(2)
                    .fixedSize(horizontal: false, vertical: true)
                HStack(spacing: 4) {
                    Text(meta.builtin ? LocString("Rules_BuiltinBadge") : LocString("Rules_CustomBadge"))
                        .font(.caption2)
                        .foregroundStyle(.secondary)
                    if meta.customized {
                        Text(LocString("Rules_CustomizedBadge"))
                            .font(.caption2)
                            .foregroundStyle(.secondary)
                    }
                }
            }
            .padding(.horizontal, 8)
            .padding(.vertical, 6)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(
                RoundedRectangle(cornerRadius: 6)
                    .fill(selected ? Color.accentColor.opacity(0.16) : Color.clear)
            )
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityIdentifier("packages.row.\(meta.id)")
        .accessibilityValue(selected ? "selected" : "not-selected")
    }

    @ViewBuilder private var packageDetailHeader: some View {
        if let meta = appState.packageDetailMeta {
            Card(nil) {
                HStack(alignment: .top) {
                    VStack(alignment: .leading, spacing: 4) {
                        Text(meta.displayName)
                            .font(.title3)
                            .fontWeight(.semibold)
                        Text(LocFormat("Rules_UsedByFormat", String(meta.enabledProfileCount))
                            + "  |  " + (meta.builtin ? LocString("Rules_BuiltinBadge") : LocString("Rules_CustomBadge"))
                            + "  |  " + LocFormat("Rules_RuleCountFormat", String(meta.ruleCount)))
                            .font(.caption)
                            .foregroundStyle(.secondary)
                    }
                    Spacer()
                    Toggle(isOn: Binding(
                        get: { appState.packageDetailMeta?.enabledForProfile ?? false },
                        set: { on in
                            Task { _ = await appState.setPackageEnabledForProfile(meta.id, enabled: on) }
                        }
                    )) {
                        Text("Enabled for this profile")
                    }
                    .toggleStyle(.checkbox)
                    .accessibilityIdentifier("packages.enabled-for-profile")
                }
                if !meta.displayDescription.isEmpty {
                    Text(meta.displayDescription)
                        .font(.callout)
                        .foregroundStyle(.secondary)
                        .fixedSize(horizontal: false, vertical: true)
                }
                HStack(spacing: 8) {
                    if !meta.builtin {
                        Button(LocString("Rules_RenameLabel")) {
                            openRenamePackageSheet(meta)
                        }
                        .accessibilityIdentifier("packages.rename")
                    }
                    Button(LocString("Rules_DuplicateAsCustomLabel")) {
                        duplicatePackage(meta)
                    }
                    .accessibilityIdentifier("packages.duplicate")
                    if !meta.builtin {
                        Button(LocString("Rules_DeletePackageLabel"), role: .destructive) {
                            confirmDeletePkg = true
                        }
                        .accessibilityIdentifier("packages.delete")
                    }
                    if meta.builtin && meta.customized {
                        Button(LocString("Prompt_ResetToDefault")) {
                            confirmResetPkg = true
                        }
                        .accessibilityIdentifier("packages.reset")
                    }
                    Spacer()
                    Button(LocString("Rules_MoveUp")) {
                        Task { _ = await appState.movePackage(meta.id, delta: -1) }
                    }
                    .accessibilityIdentifier("packages.move-up")
                    Button(LocString("Rules_MoveDown")) {
                        Task { _ = await appState.movePackage(meta.id, delta: 1) }
                    }
                    .accessibilityIdentifier("packages.move-down")
                }
            }
        } else {
            Card(nil) {
                Text(LocString("Rules_PackagesTab"))
                    .foregroundStyle(.secondary)
            }
        }
    }

    private var rulesListCard: some View {
        Card("Rules") {
            if appState.packageDetailRules.isEmpty {
                Text(LocString("Rules_NameOptionalPlaceholder"))
                    .foregroundStyle(.secondary)
                    .font(.callout)
            } else {
                ForEach(appState.packageDetailRules) { rule in
                    RuleRowView(pkgId: appState.selectedPackageID ?? "", rule: rule)
                }
            }
        }
    }

    private var addRuleSection: some View {
        VStack(spacing: 8) {
            Button {
                addRuleExpanded.toggle()
            } label: {
                HStack(spacing: 6) {
                    Image(systemName: addRuleExpanded ? "chevron.down" : "chevron.right")
                        .font(.caption)
                    Text("Add rule")
                        .fontWeight(.semibold)
                    Spacer()
                }
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .foregroundStyle(Color.primary)
            .padding(10)
            .background(RoundedRectangle(cornerRadius: 8).fill(Color(nsColor: .controlBackgroundColor)))
            .accessibilityIdentifier("rules.new.toggle")

            if addRuleExpanded {
                addRuleCard
            }
        }
    }

    private var addRuleCard: some View {
        Card("Add rule") {
            HStack(spacing: 8) {
                typeChoiceButton(isKeywordChoice: true, currentKeyword: $newRuleIsKeyword, idKeyword: "rules.new.type.keyword", idRegex: "rules.new.type.regex")
                typeChoiceButton(isKeywordChoice: false, currentKeyword: $newRuleIsKeyword, idKeyword: "rules.new.type.keyword", idRegex: "rules.new.type.regex")
                if let meta = appState.packageDetailMeta {
                    Text(LocFormat("Rules_AddToLabelFormat", meta.displayName))
                        .font(.callout)
                        .foregroundStyle(.secondary)
                        .lineLimit(1)
                }
            }
            HStack(spacing: 8) {
                TextField(LocString("Rules_ValueColumn"), text: $newValue)
                    .textFieldStyle(.roundedBorder)
                    .accessibilityIdentifier("rules.new.value")
                TextField(LocString("Rules_NameOptionalPlaceholder"), text: $newName)
                    .textFieldStyle(.roundedBorder)
                    .frame(maxWidth: 200)
                    .accessibilityIdentifier("rules.new.name")
            }
            HStack(spacing: 12) {
                if newRuleIsKeyword {
                    Toggle(LocString("Rules_CaseSensitiveLabel"), isOn: $newCase)
                        .toggleStyle(.checkbox)
                        .accessibilityIdentifier("rules.new.case-sensitive")
                    Toggle(LocString("Rules_WholeWordLabel"), isOn: $newWhole)
                        .toggleStyle(.checkbox)
                        .accessibilityIdentifier("rules.new.whole-word")
                } else {
                    Toggle(LocString("Rules_IgnoreCaseLabel"), isOn: $newIgnoreCase)
                        .toggleStyle(.checkbox)
                        .accessibilityIdentifier("rules.new.ignore-case")
                }
                Spacer()
                Button(LocString("HomePage_Regex_AddButton.Content")) {
                    addRuleFromForm()
                }
                .buttonStyle(.borderedProminent)
                .accessibilityIdentifier("rules.add")
            }
        }
    }

    private func typeChoiceButton(isKeywordChoice: Bool, currentKeyword: Binding<Bool>, idKeyword: String, idRegex: String) -> some View {
        let selected = currentKeyword.wrappedValue == isKeywordChoice
        return Button {
            currentKeyword.wrappedValue = isKeywordChoice
        } label: {
            Text(isKeywordChoice ? LocString("Rules_KeywordType") : LocString("Rules_RegexType"))
                .fontWeight(selected ? .semibold : .regular)
        }
        .buttonStyle(.bordered)
        .tint(selected ? .accentColor : nil)
        .accessibilityIdentifier(isKeywordChoice ? idKeyword : idRegex)
    }

    // MARK: - Allowlist

    private var allowlistView: some View {
        VStack(spacing: 14) {
            Card(nil) {
                Toggle(isOn: Binding(
                    get: { appState.allowlist.enabled },
                    set: { on in Task { _ = await appState.setAllowlistEnabled(on) } }
                )) {
                    LocText("Allowlist_EnableMasterLabel")
                }
                .toggleStyle(.switch)
                .accessibilityIdentifier("allowlist.enabled")

                if !appState.allowlist.enabled {
                    Text(LocString("Allowlist_OffStatus"))
                        .font(.callout)
                        .foregroundStyle(.red)
                }
                HintText(key: "Allowlist_Intro")
                HintText(key: "Allowlist_OverlapHint")
            }

            Card("Allowlist") {
                HStack(spacing: 8) {
                    typeChoiceButton(isKeywordChoice: true, currentKeyword: $allowIsKeyword, idKeyword: "allowlist.type.keyword", idRegex: "allowlist.type.regex")
                    typeChoiceButton(isKeywordChoice: false, currentKeyword: $allowIsKeyword, idKeyword: "allowlist.type.keyword", idRegex: "allowlist.type.regex")
                    TextField(LocString("Allowlist_ValuePlaceholder"), text: $allowValue)
                        .textFieldStyle(.roundedBorder)
                        .accessibilityIdentifier("allowlist.new.value")
                    TextField(LocString("Allowlist_NotePlaceholder"), text: $allowNote)
                        .textFieldStyle(.roundedBorder)
                        .frame(maxWidth: 180)
                        .accessibilityIdentifier("allowlist.new.name")
                }
                HStack(spacing: 12) {
                    if allowIsKeyword {
                        Toggle(LocString("Rules_CaseSensitiveLabel"), isOn: $allowCase)
                            .toggleStyle(.checkbox)
                            .accessibilityIdentifier("allowlist.new.case-sensitive")
                        Toggle(LocString("Rules_WholeWordLabel"), isOn: $allowWhole)
                            .toggleStyle(.checkbox)
                            .accessibilityIdentifier("allowlist.new.whole-word")
                    } else {
                        Toggle(LocString("Rules_IgnoreCaseLabel"), isOn: $newIgnoreCase)
                            .toggleStyle(.checkbox)
                            .accessibilityIdentifier("allowlist.new.ignore-case")
                    }
                    Spacer()
                    Button(LocString("HomePage_Regex_AddButton.Content")) {
                        allowAddClicked()
                    }
                    .buttonStyle(.borderedProminent)
                    .accessibilityIdentifier("allowlist.add")
                }
            }

            Card("Allowlist entries") {
                if appState.allowlist.entries.isEmpty {
                    Text(LocString("Rules_UnnamedLabel"))
                        .foregroundStyle(.secondary)
                } else {
                    ForEach(appState.allowlist.entries) { entry in
                        AllowlistRowView(entry: entry)
                    }
                }
            }
        }
    }

    // MARK: - Test rules panel

    private var testRulesView: some View {
        Card("Test_PanelTitle") {
            TextEditor(text: $testInput)
                .font(.system(.body, design: .monospaced))
                .frame(minHeight: 90, maxHeight: 180)
                .overlay(RoundedRectangle(cornerRadius: 4).stroke(Color.secondary.opacity(0.25)))
                .accessibilityIdentifier("rules.test.input")
            HStack {
                Toggle(isOn: $testIncludeAI) {
                    LocText("Test_IncludeAiLabel")
                }
                .toggleStyle(.checkbox)
                .accessibilityIdentifier("rules.test.include-ai")
                Spacer()
                Button(LocString("Test_RunButton")) {
                    runTest()
                }
                .buttonStyle(.borderedProminent)
                .disabled(testRunning)
                .accessibilityIdentifier("rules.test.run")
            }
            TextEditor(text: .constant(testOutput))
                .font(.system(.body, design: .monospaced))
                .frame(minHeight: 110, maxHeight: 240)
                .accessibilityIdentifier("rules.test.output")
            Text(testSummary)
                .font(.callout)
                .foregroundStyle(.secondary)
                .textSelection(.enabled)
                .accessibilityIdentifier("rules.test.summary")
        }
    }

    // MARK: - Flows

    private func addRuleFromForm() {
        guard let pkgId = appState.selectedPackageID else { return }
        let raw = newValue.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !raw.isEmpty else { return }
        var body: [String: Any] = [:]
        if newRuleIsKeyword {
            body["type"] = "keyword"
            body["value"] = newValue
            body["case_sensitive"] = newCase
            body["whole_word"] = newWhole
        } else {
            body["type"] = "regex"
            body["value"] = newIgnoreCase && !raw.hasPrefix("(?i)") ? "(?i)" + raw : newValue
        }
        if !newName.trimmingCharacters(in: .whitespaces).isEmpty {
            body["name"] = newName.trimmingCharacters(in: .whitespacesAndNewlines)
        }
        if let pid = appState.selectedProfileID { body["profileId"] = pid }
        Task {
            switch await appState.addPackageRule(pkgId: pkgId, body: body) {
            case .success:
                newValue = ""
                newName = ""
            case .failure(let error):
                errorAlert = ErrorAlert(titleKey: "Dialog_ValidationError_Title", message: error.surfacedMessage)
            }
        }
    }

    private func allowAddClicked() {
        let raw = allowValue
        guard !raw.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else { return }
        var body: [String: Any] = [:]
        if allowIsKeyword {
            body["type"] = "keyword"
            body["value"] = raw
            body["case_sensitive"] = allowCase
            body["whole_word"] = allowWhole
        } else {
            body["type"] = "regex"
            body["value"] = newIgnoreCase && !raw.hasPrefix("(?i)") ? "(?i)" + raw : raw
        }
        let note = allowNote.trimmingCharacters(in: .whitespacesAndNewlines)
        if !note.isEmpty { body["name"] = note }
        Task { await performAllowAdd(body, confirm: false) }
    }

    private func performAllowAdd(_ body: [String: Any], confirm: Bool) async {
        switch await appState.addAllowlistEntry(body: body, confirmBroad: confirm) {
        case .success(true):
            allowValue = ""
            allowNote = ""
            pendingBroadBody = nil
        case .success(false):
            pendingBroadBody = body
            showBroadConfirm = true
        case .failure(let error):
            errorAlert = ErrorAlert(titleKey: "Dialog_ValidationError_Title", message: error.surfacedMessage)
        }
    }

    private func runTest() {
        testRunning = true
        let input = testInput
        let includeAI = testIncludeAI
        Task {
            defer { testRunning = false }
            switch await appState.testRedaction(text: input, includeAI: includeAI) {
            case .success(let summary):
                testOutput = summary.redactedText
                testSummary = summary.detailLines.joined(separator: "\n")
            case .failure(let error):
                testSummary = error.surfacedMessage
            }
        }
    }

    private func openNewPackageSheet() {
        packageSheetIsNew = true
        packageSheetName = ""
        packageSheetDesc = ""
        showPackageSheet = true
    }

    private func openRenamePackageSheet(_ meta: RulePackageMeta) {
        packageSheetIsNew = false
        packageSheetName = meta.name
        packageSheetDesc = meta.description
        showPackageSheet = true
    }

    private func duplicatePackage(_ meta: RulePackageMeta) {
        let suggested = meta.displayName + " (copy)"
        Task {
            switch await appState.createOrDuplicatePackage(name: suggested, duplicateFrom: meta.id) {
            case .success:
                break
            case .failure(let error):
                errorAlert = ErrorAlert(titleKey: "Dialog_Error_Title", message: error.surfacedMessage)
            }
        }
    }

    private var packageEditorSheet: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text(packageSheetIsNew ? LocString("Rules_NewPackageDialogTitle") : LocString("Rules_RenamePackageDialogTitle"))
                .font(.headline)
            Text(LocString("Rules_PackageNameLabel"))
                .font(.caption)
            TextField("", text: $packageSheetName)
                .textFieldStyle(.roundedBorder)
                .accessibilityIdentifier("packages.editor.name")
            Text(LocString("Rules_PackageDescriptionLabel"))
                .font(.caption)
            TextField("", text: $packageSheetDesc)
                .textFieldStyle(.roundedBorder)
                .accessibilityIdentifier("packages.editor.desc")
            HStack {
                Spacer()
                Button(LocString("Dialog_CancelButton")) { showPackageSheet = false }
                Button(LocString("Common_Save")) { savePackageSheet() }
                    .buttonStyle(.borderedProminent)
                    .accessibilityIdentifier("packages.editor.save")
            }
        }
        .padding(20)
        .frame(width: 420)
    }

    private func savePackageSheet() {
        let name = packageSheetName.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !name.isEmpty else { return }
        let desc = packageSheetDesc
        Task {
            if packageSheetIsNew {
                switch await appState.createOrDuplicatePackage(name: name, description: desc) {
                case .success:
                    showPackageSheet = false
                case .failure(let error):
                    errorAlert = ErrorAlert(titleKey: "Dialog_Error_Title", message: error.surfacedMessage)
                }
            } else if let id = appState.selectedPackageID {
                switch await appState.updatePackageMeta(id: id, name: name, description: desc) {
                case .success:
                    showPackageSheet = false
                case .failure(let error):
                    errorAlert = ErrorAlert(titleKey: "Dialog_Error_Title", message: error.surfacedMessage)
                }
            } else {
                showPackageSheet = false
            }
        }
    }

    private func exportClicked() {
        guard let pkgId = appState.selectedPackageID else { return }
        Task {
            let res = await appState.exportPackageData(id: pkgId)
            guard case .success(let data) = res else {
                if case .failure(let e) = res {
                    errorAlert = ErrorAlert(titleKey: "Dialog_Error_Title", message: e.surfacedMessage)
                }
                return
            }
            let panel = NSSavePanel()
            panel.nameFieldStringValue = "\(pkgId).arpkg.json"
            panel.canCreateDirectories = true
            panel.begin { response in
                guard response == .OK, let url = panel.url else { return }
                let accessing = url.startAccessingSecurityScopedResource()
                defer { if accessing { url.stopAccessingSecurityScopedResource() } }
                do {
                    try data.write(to: url, options: .atomic)
                } catch {
                    Task { @MainActor in
                        self.errorAlert = ErrorAlert(titleKey: "Dialog_Error_Title", message: error.localizedDescription)
                    }
                }
            }
        }
    }

    private func importClicked() {
        let panel = NSOpenPanel()
        panel.canChooseFiles = true
        panel.canChooseDirectories = false
        panel.allowsMultipleSelection = false
        panel.allowedContentTypes = [UTType.json]
        panel.begin { response in
            guard response == .OK, let url = panel.url else { return }
            let accessing = url.startAccessingSecurityScopedResource()
            defer { if accessing { url.stopAccessingSecurityScopedResource() } }
            guard let data = try? Data(contentsOf: url) else {
                Task { @MainActor in
                    self.errorAlert = ErrorAlert(titleKey: "Rules_InvalidPackageFileTitle", message: "")
                }
                return
            }
            Task { @MainActor in
                let res = await appState.previewImportPackage(data: data)
                switch res {
                case .success(let preview):
                    if preview.conflict != "none" {
                        pendingImportData = data
                        pendingImportPreview = preview
                        showImportConflict = true
                    } else {
                        await performCommitImport(data: data, onConflict: "rename")
                    }
                case .failure(let error):
                    errorAlert = ErrorAlert(titleKey: "Rules_ImportFailedTitle", message: error.surfacedMessage)
                }
            }
        }
    }

    private func commitPendingImport(onConflict: String) {
        guard let data = pendingImportData else { return }
        pendingImportData = nil
        Task { await performCommitImport(data: data, onConflict: onConflict) }
    }

    private func performCommitImport(data: Data, onConflict: String) async {
        switch await appState.commitImportPackage(data: data, onConflict: onConflict) {
        case .success:
            break
        case .failure(let error):
            errorAlert = ErrorAlert(titleKey: "Rules_ImportFailedTitle", message: error.surfacedMessage)
        }
    }
}

// MARK: - Rule row

private struct RuleRowView: View {
    @EnvironmentObject var appState: AppState
    let pkgId: String
    let rule: PackRuleItem

    @State private var valueText: String
    @State private var nameText: String
    @State private var errorAlert: ErrorAlert?

    init(pkgId: String, rule: PackRuleItem) {
        self.pkgId = pkgId
        self.rule = rule
        _valueText = State(initialValue: rule.value)
        _nameText = State(initialValue: rule.name)
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack(spacing: 8) {
                Toggle(isOn: Binding(
                    get: { rule.enabledForProfile },
                    set: { on in Task { _ = await appState.setPackageRuleEnabled(pkgId: pkgId, ruleId: rule.id, enabled: on) } }
                )) { EmptyView() }
                .toggleStyle(.checkbox)
                .labelsHidden()
                .accessibilityLabel(Text(LocString("Rules_OverrideHint")))
                .accessibilityIdentifier("rules.row.\(rule.id).enabled")

                Text(rule.isKeyword ? LocString("Rules_KeywordType") : LocString("Rules_RegexType"))
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .frame(width: 52, alignment: .leading)

                TextField(LocString("Rules_NameOptionalPlaceholder"), text: $nameText)
                    .textFieldStyle(.roundedBorder)
                    .frame(maxWidth: .infinity)
                    .accessibilityIdentifier("rules.row.\(rule.id).name")

                if rule.isKeyword {
                    Button(LocString(rule.caseSensitive ? "Common_Yes" : "Common_No")) {
                        Task { _ = await appState.updatePackageRule(pkgId: pkgId, ruleId: rule.id, patch: ["case_sensitive": !rule.caseSensitive]) }
                    }
                    .help(LocString("Rules_CaseSensitiveLabel"))
                    .accessibilityIdentifier("rules.row.\(rule.id).case")
                    Toggle(LocString("Rules_WholeWordLabel"), isOn: Binding(
                        get: { rule.wholeWord },
                        set: { on in Task { _ = await appState.updatePackageRule(pkgId: pkgId, ruleId: rule.id, patch: ["whole_word": on]) } }
                    ))
                    .toggleStyle(.checkbox)
                    .accessibilityIdentifier("rules.row.\(rule.id).whole-word")
                } else {
                    Toggle(LocString("Rules_IgnoreCaseLabel"), isOn: Binding(
                        get: { rule.ignoreCase },
                        set: { on in toggleRegexIgnoreCase(on) }
                    ))
                    .toggleStyle(.checkbox)
                    .accessibilityIdentifier("rules.row.\(rule.id).ignore-case")
                }

                Button(role: .destructive) {
                    Task { _ = await appState.deletePackageRule(pkgId: pkgId, ruleId: rule.id) }
                } label: {
                    Image(systemName: "trash")
                }
                .accessibilityLabel(Text(LocString("Dialog_RemoveButton")))
                .accessibilityIdentifier("rules.row.\(rule.id).delete")
            }

            TextField(LocString("Rules_ValueColumn"), text: $valueText)
                .textFieldStyle(.roundedBorder)
                .font(.system(.body, design: .monospaced))
                .frame(maxWidth: .infinity)
                .accessibilityIdentifier("rules.row.\(rule.id).value")
        }
        .padding(10)
        .background(RoundedRectangle(cornerRadius: 6).stroke(Color.secondary.opacity(0.2)))
        .onChange(of: rule.value) { newVal in
            if valueText != newVal { valueText = newVal }
        }
        .onChange(of: rule.name) { newVal in
            if nameText != newVal { nameText = newVal }
        }
        .task(id: valueText) {
            let trimmed = valueText.trimmingCharacters(in: .whitespacesAndNewlines)
            let oldTrimmed = rule.value.trimmingCharacters(in: .whitespacesAndNewlines)
            guard trimmed != oldTrimmed, !trimmed.isEmpty else { return }
            try? await Task.sleep(nanoseconds: 750_000_000)
            guard !Task.isCancelled else { return }
            var sendVal = valueText
            if !rule.isKeyword && rule.ignoreCase && !sendVal.hasPrefix("(?i)") {
                sendVal = "(?i)" + sendVal
            }
            let res = await appState.updatePackageRule(pkgId: pkgId, ruleId: rule.id, patch: ["value": sendVal])
            if case .failure(let error) = res {
                valueText = rule.value
                errorAlert = ErrorAlert(titleKey: "Dialog_ValidationError_Title", message: error.surfacedMessage)
            }
        }
        .task(id: nameText) {
            guard nameText != rule.name else { return }
            try? await Task.sleep(nanoseconds: 850_000_000)
            guard !Task.isCancelled else { return }
            _ = await appState.updatePackageRule(pkgId: pkgId, ruleId: rule.id, patch: ["name": nameText])
        }
        .alert(item: $errorAlert) { alert in
            Alert(title: Text(LocString(alert.titleKey)), message: Text(alert.message),
                  dismissButton: .default(Text(LocString("Dialog_OKButton"))))
        }
    }

    private func toggleRegexIgnoreCase(_ on: Bool) {
        let trimmed = valueText.trimmingCharacters(in: .whitespaces)
        let bare = trimmed.hasPrefix("(?i)") ? String(trimmed.dropFirst(4)) : trimmed
        let next = on ? "(?i)" + bare : bare
        Task { _ = await appState.updatePackageRule(pkgId: pkgId, ruleId: rule.id, patch: ["value": next]) }
    }
}

// MARK: - Allowlist row

private struct AllowlistRowView: View {
    @EnvironmentObject var appState: AppState
    let entry: AllowlistEntryModel

    @State private var valueText: String

    init(entry: AllowlistEntryModel) {
        self.entry = entry
        _valueText = State(initialValue: entry.value)
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack(spacing: 8) {
                Toggle(isOn: Binding(
                    get: { entry.enabled },
                    set: { on in Task { _ = await appState.updateAllowlistEntry(entryId: entry.id, patch: ["enabled": on]) } }
                )) { EmptyView() }
                .toggleStyle(.checkbox)
                .labelsHidden()
                .accessibilityLabel(Text(LocString("Allowlist_EnableMasterLabel")))
                .accessibilityIdentifier("allowlist.row.\(entry.id).enabled")

                Text(entry.isKeyword ? LocString("Rules_KeywordType") : LocString("Rules_RegexType"))
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .frame(width: 58, alignment: .leading)

                TextField(LocString("Rules_ValueColumn"), text: $valueText)
                    .textFieldStyle(.roundedBorder)
                    .accessibilityIdentifier("allowlist.row.\(entry.id).value")

                Spacer()

                Button {
                    Task { _ = await appState.deleteAllowlistEntry(entryId: entry.id) }
                } label: {
                    Image(systemName: "trash")
                }
                .accessibilityLabel(Text(LocString("Dialog_RemoveButton")))
                .accessibilityIdentifier("allowlist.row.\(entry.id).delete")
            }
            HStack(spacing: 10) {
                if entry.isKeyword {
                    Toggle(LocString("Rules_CaseSensitiveLabel"), isOn: Binding(
                        get: { entry.caseSensitive },
                        set: { on in Task { _ = await appState.updateAllowlistEntry(entryId: entry.id, patch: ["case_sensitive": on]) } }
                    ))
                    .toggleStyle(.checkbox)
                    .accessibilityIdentifier("allowlist.row.\(entry.id).case-sensitive")
                    Toggle(LocString("Rules_WholeWordLabel"), isOn: Binding(
                        get: { entry.wholeWord },
                        set: { on in Task { _ = await appState.updateAllowlistEntry(entryId: entry.id, patch: ["whole_word": on]) } }
                    ))
                    .toggleStyle(.checkbox)
                    .accessibilityIdentifier("allowlist.row.\(entry.id).whole-word")
                } else {
                    Toggle(LocString("Rules_IgnoreCaseLabel"), isOn: Binding(
                        get: { entry.ignoreCase },
                        set: { on in
                            let trimmed = valueText.trimmingCharacters(in: .whitespaces)
                            let bare = trimmed.hasPrefix("(?i)") ? String(trimmed.dropFirst(4)) : trimmed
                            let next = on ? "(?i)" + bare : bare
                            Task { _ = await appState.updateAllowlistEntry(entryId: entry.id, patch: ["value": next]) }
                        }
                    ))
                    .toggleStyle(.checkbox)
                    .accessibilityIdentifier("allowlist.row.\(entry.id).ignore-case")
                }
                Spacer()
            }
        }
        .padding(8)
        .background(RoundedRectangle(cornerRadius: 6).stroke(Color.secondary.opacity(0.2)))
        .onChange(of: entry.value) { newVal in
            if valueText != newVal { valueText = newVal }
        }
        .task(id: valueText) {
            let trimmed = valueText.trimmingCharacters(in: .whitespacesAndNewlines)
            guard trimmed != entry.value.trimmingCharacters(in: .whitespacesAndNewlines), !trimmed.isEmpty else { return }
            try? await Task.sleep(nanoseconds: 750_000_000)
            guard !Task.isCancelled else { return }
            _ = await appState.updateAllowlistEntry(entryId: entry.id, patch: ["value": trimmed])
        }
    }
}
