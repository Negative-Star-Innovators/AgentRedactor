import SwiftUI
import AppKit
import UniformTypeIdentifiers

/// Rules tab: Packages / Allowlist sub-tabs (dry-run lives on the top-level Test tab).
/// Thin SwiftUI client over AppState package/allowlist API
/// methods; rule/package toggles and text edits save immediately (debounced for
/// typing) without touching Proxy or AI card fields.
struct RulesView: View {
    @EnvironmentObject var appState: AppState
    @Environment(\.layoutDirection) private var layoutDirection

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
    @State private var allowIgnoreCase = false


    @State private var errorAlert: ErrorAlert?
    @State private var confirmDeletePkg = false
    @State private var showBuiltinSheet = false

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
                Spacer()
                if let profile = currentProfile {
                    Text(LocFormat("Rules_ProfileScopeFormat", profile.alias))
                        .font(.caption)
                        .foregroundStyle(.secondary)
                        .lineLimit(1)
                        .padding(.leading, 6)
                }
            }

            if subTab == 0 {
                packagesView
            } else {
                allowlistView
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
            Text(appState.packageDetailMeta?.builtin == true
                 ? LocString("Rules_DeleteBuiltinConfirmMessage")
                 : LocString("Rules_DeletePackageConfirmMessage"))
        }
        .sheet(isPresented: $showBuiltinSheet) {
            BuiltinPackagesSheet()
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
        VStack(alignment: .leading, spacing: 14) {
            packageDetailHeader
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
                    if appState.disabledPackagesExpanded || !searchText.trimmingCharacters(in: .whitespaces).isEmpty {
                        ForEach(disabledMetas) { meta in
                            packageRowButton(meta)
                        }
                    }
                    LazyVGrid(columns: [GridItem(.flexible(), spacing: 8), GridItem(.flexible(), spacing: 8)], spacing: 8) {
                        Button { openNewPackageSheet() } label: {
                            Text(LocString("Rules_NewShortBtn")).font(.caption).frame(maxWidth: .infinity)
                        }
                        .buttonStyle(.bordered)
                        .controlSize(.small)
                        .help(LocString("Rules_NewPackageButton"))
                        .accessibilityLabel(Text(LocString("Rules_NewPackageButton")))
                        .accessibilityIdentifier("packages.new")

                        Button { showBuiltinSheet = true } label: {
                            Text(LocString("Rules_BuiltinBadge")).font(.caption).frame(maxWidth: .infinity)
                        }
                        .buttonStyle(.bordered)
                        .controlSize(.small)
                        .help(LocString("Rules_AddBuiltinPackagesBtn"))
                        .accessibilityLabel(Text(LocString("Rules_AddBuiltinPackagesBtn")))
                        .accessibilityIdentifier("packages.add-builtin")

                        Button { importClicked() } label: {
                            Text(LocString("Rules_ImportShortBtn")).font(.caption).frame(maxWidth: .infinity)
                        }
                        .buttonStyle(.bordered)
                        .controlSize(.small)
                        .help(LocString("Rules_ImportButton"))
                        .accessibilityLabel(Text(LocString("Rules_ImportButton")))
                        .accessibilityIdentifier("packages.import")

                        Button { exportClicked() } label: {
                            Text(LocString("Rules_ExportShortBtn")).font(.caption).frame(maxWidth: .infinity)
                        }
                        .buttonStyle(.bordered)
                        .controlSize(.small)
                        .help(LocString("Rules_ExportButton"))
                        .accessibilityLabel(Text(LocString("Rules_ExportButton")))
                        .disabled(appState.packageDetailMeta == nil)
                        .accessibilityIdentifier("packages.export")
                    }
                    .padding(.top, 4)
                }
            }
            .frame(width: 255, alignment: .top)

            VStack(spacing: 14) {
                if appState.packageDetailMeta?.builtin != true {
                    addRuleSection
                }
                rulesListCard
            }
            .frame(maxWidth: .infinity, alignment: .top)
            }
        }
    }

    private func packageRowButton(_ meta: RulePackageMeta) -> some View {
        let selected = appState.selectedPackageID == meta.id
        return HStack(alignment: .center, spacing: 4) {
            Toggle(isOn: Binding(
                get: { meta.enabledForProfile },
                set: { on in Task { _ = await appState.setPackageEnabledForProfile(meta.id, enabled: on) } }
            )) { EmptyView() }
            .toggleStyle(.checkbox)
            .labelsHidden()
            .controlSize(.small)
            .accessibilityLabel(Text(meta.displayName))
            .accessibilityIdentifier("packages.enable.\(meta.id)")

            Button {
                Task { await appState.selectPackage(id: meta.id) }
            } label: {
                VStack(alignment: .leading, spacing: 2) {
                    Text(meta.displayName)
                        .font(.callout)
                        .fontWeight(.semibold)
                        .foregroundStyle(Color.primary)
                        .lineLimit(2)
                        .fixedSize(horizontal: false, vertical: true)
                    Text(LocFormat("Rules_UsedByFormat", String(meta.enabledProfileCount))
                         + "  |  " + (meta.builtin ? LocString("Rules_BuiltinBadge") : LocString("Rules_CustomBadge")))
                        .font(.caption2)
                        .foregroundStyle(.secondary)
                        .fixedSize(horizontal: false, vertical: true)
                }
                .padding(.horizontal, 6)
                .padding(.vertical, 4)
                .frame(maxWidth: .infinity, alignment: .leading)
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityIdentifier("packages.row.\(meta.id)")
            .accessibilityValue(selected ? "selected" : "not-selected")

            VStack(spacing: 2) {
                Button { Task { _ = await appState.movePackage(meta.id, delta: -1) } } label: {
                    Image(systemName: "chevron.up").font(.system(size: 9, weight: .bold)).frame(width: 18, height: 14)
                }
                .buttonStyle(.borderless)
                .help(LocString("Rules_MoveUp"))
                .accessibilityLabel(Text(LocString("Rules_MoveUp")))
                .accessibilityIdentifier("packages.row.\(meta.id).move-up")
                Button { Task { _ = await appState.movePackage(meta.id, delta: 1) } } label: {
                    Image(systemName: "chevron.down").font(.system(size: 9, weight: .bold)).frame(width: 18, height: 14)
                }
                .buttonStyle(.borderless)
                .help(LocString("Rules_MoveDown"))
                .accessibilityLabel(Text(LocString("Rules_MoveDown")))
                .accessibilityIdentifier("packages.row.\(meta.id).move-down")
            }
        }
        .padding(2)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(
            RoundedRectangle(cornerRadius: 6)
                .fill(selected ? Color.accentColor.opacity(0.16) : Color.clear)
        )
    }

    @ViewBuilder private var packageDetailHeader: some View {
        if let meta = appState.packageDetailMeta {
            Card(nil) {
                HStack(alignment: .center, spacing: 8) {
                    Text(meta.displayName)
                        .font(.title3)
                        .fontWeight(.semibold)
                        .lineLimit(1)
                        .accessibilityIdentifier("packages.detail.title")
                    Spacer(minLength: 8)
                    if !meta.builtin {
                        Button(LocString("Rules_RenameLabel")) {
                            openRenamePackageSheet(meta)
                        }
                        .controlSize(.small)
                        .accessibilityIdentifier("packages.rename")
                    }
                    Button(LocString("Rules_DuplicateAsCustomLabel")) {
                        duplicatePackage(meta)
                    }
                    .controlSize(.small)
                    .accessibilityIdentifier("packages.duplicate")
                    Button(LocString("Rules_DeletePackageLabel"), role: .destructive) {
                        confirmDeletePkg = true
                    }
                    .controlSize(.small)
                    .accessibilityIdentifier("packages.delete")
                }
                Text(LocFormat("Rules_UsedByFormat", String(meta.enabledProfileCount))
                    + "  |  " + (meta.builtin ? LocString("Rules_BuiltinBadge") : LocString("Rules_CustomBadge"))
                    + "  |  " + LocFormat("Rules_RuleCountFormat", String(meta.ruleCount)))
                    .font(.caption)
                    .foregroundStyle(.secondary)
                if !meta.displayDescription.isEmpty {
                    Text(meta.displayDescription)
                        .font(.callout)
                        .foregroundStyle(.secondary)
                        .fixedSize(horizontal: false, vertical: true)
                }
            }
            .accessibilityIdentifier("packages.detail.card")
        } else {
            Card(nil) {
                Text(LocString("Rules_PackagesTab"))
                    .foregroundStyle(.secondary)
            }
        }
    }

    private var rulesListCard: some View {
        Card("Tab_Rules") {
            if appState.packageDetailRules.isEmpty {
                Text(LocString("Rules_NameOptionalPlaceholder"))
                    .foregroundStyle(.secondary)
                    .font(.callout)
            } else {
                VStack(alignment: .leading, spacing: 0) {
                    ForEach(Array(appState.packageDetailRules.enumerated()), id: \.element.id) { pair in
                        RuleRowView(pkgId: appState.selectedPackageID ?? "", rule: pair.element)
                            .id("\(appState.selectedPackageID ?? "")/\(pair.element.id)")
                        if pair.offset < appState.packageDetailRules.count - 1 {
                            Divider()
                        }
                    }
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
                    Text(LocString("Rules_AddRuleToggleLabel"))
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
        Card("Rules_AddRuleToggleLabel") {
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
                    .environment(\.layoutDirection, newRuleIsKeyword ? layoutDirection : .leftToRight)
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

    private var allowlistTypeBinding: Binding<Bool> {
        Binding(
            get: { allowIsKeyword },
            set: { newVal in
                allowIsKeyword = newVal
                allowCase = false
                allowIgnoreCase = false
            }
        )
    }

    private var allowlistView: some View {
        VStack(alignment: .leading, spacing: 14) {
            Card(nil) {
                Text(LocString("Allowlist_Intro"))
                    .font(.callout)
                    .fixedSize(horizontal: false, vertical: true)
                HintText(key: "Allowlist_OverlapHint")
            }

            HStack(spacing: 14) {
                Toggle(isOn: Binding(
                    get: { appState.allowlist.enabled },
                    set: { on in Task { _ = await appState.setAllowlistEnabled(on) } }
                )) {
                    LocText("Allowlist_EnableMasterLabel")
                }
                .toggleStyle(.checkbox)
                .accessibilityIdentifier("allowlist.enabled")

                if !appState.allowlist.enabled {
                    Text(LocString("Allowlist_OffStatus"))
                        .font(.callout)
                        .foregroundStyle(.red)
                }
                Spacer()
            }

            Card(nil) {
                HStack(spacing: 8) {
                    typeChoiceButton(isKeywordChoice: true, currentKeyword: allowlistTypeBinding, idKeyword: "allowlist.type.keyword", idRegex: "allowlist.type.regex")
                    typeChoiceButton(isKeywordChoice: false, currentKeyword: allowlistTypeBinding, idKeyword: "allowlist.type.keyword", idRegex: "allowlist.type.regex")
                    Spacer()
                }
                HStack(spacing: 8) {
                    TextField(LocString("Allowlist_ValuePlaceholder"), text: $allowValue)
                        .textFieldStyle(.roundedBorder)
                        .accessibilityIdentifier("allowlist.new.value")
                        .environment(\.layoutDirection, allowIsKeyword ? layoutDirection : .leftToRight)
                    TextField(LocString("Allowlist_NotePlaceholder"), text: $allowNote)
                        .textFieldStyle(.roundedBorder)
                        .frame(width: 180)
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
                        Toggle(LocString("Rules_IgnoreCaseLabel"), isOn: $allowIgnoreCase)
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

            VStack(alignment: .leading, spacing: 8) {
                ForEach(appState.allowlist.entries) { entry in
                    AllowlistRowView(entry: entry)
                }
            }
            .frame(maxWidth: .infinity, alignment: .leading)
        }
    }

    private func addRuleFromForm() {
        guard appState.packageDetailMeta?.builtin != true else { return }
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
            body["value"] = allowIgnoreCase && !raw.hasPrefix("(?i)") ? "(?i)" + raw : raw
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
        let suggested = meta.displayName + LocString("Rules_CopySuffix")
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
    @Environment(\.layoutDirection) private var layoutDirection
    let pkgId: String
    let rule: PackRuleItem

    @State private var valueText: String
    @State private var nameText: String
    @State private var valueDirty = false
    @State private var nameDirty = false
    @State private var errorAlert: ErrorAlert?

    private var isBuiltin: Bool { appState.packageDetailMeta?.builtin ?? false }

    init(pkgId: String, rule: PackRuleItem) {
        self.pkgId = pkgId
        self.rule = rule
        _valueText = State(initialValue: rule.value)
        _nameText = State(initialValue: rule.displayName)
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

                if isBuiltin {
                    Text(rule.displayName)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .accessibilityIdentifier("rules.row.\(rule.id).name")
                } else {
                    TextField(LocString("Rules_NameOptionalPlaceholder"), text: Binding(
                        get: { nameText },
                        set: { nameText = $0; nameDirty = true }
                    ))
                        .textFieldStyle(.roundedBorder)
                        .frame(maxWidth: .infinity)
                        .accessibilityIdentifier("rules.row.\(rule.id).name")
                }

                if isBuiltin {
                    EmptyView()
                } else if rule.isKeyword {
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

                if !isBuiltin {
                    Button(role: .destructive) {
                        Task { _ = await appState.deletePackageRule(pkgId: pkgId, ruleId: rule.id) }
                    } label: {
                        Image(systemName: "trash")
                    }
                    .accessibilityLabel(Text(LocString("Dialog_RemoveButton")))
                    .accessibilityIdentifier("rules.row.\(rule.id).delete")
                }
            }

            if isBuiltin {
                Text(rule.value)
                    .font(.system(.body, design: .monospaced))
                    .textSelection(.enabled)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .accessibilityIdentifier("rules.row.\(rule.id).value")
                    .environment(\.layoutDirection, rule.isKeyword ? layoutDirection : .leftToRight)
            } else {
                TextField(LocString("Rules_ValueColumn"), text: Binding(
                    get: { valueText },
                    set: { valueText = $0; valueDirty = true }
                ))
                    .textFieldStyle(.roundedBorder)
                    .font(.system(.body, design: .monospaced))
                    .frame(maxWidth: .infinity)
                    .accessibilityIdentifier("rules.row.\(rule.id).value")
                    .environment(\.layoutDirection, rule.isKeyword ? layoutDirection : .leftToRight)
            }
        }
        .padding(EdgeInsets(top: 8, leading: 0, bottom: 8, trailing: 0))
        .onChange(of: rule.value) { newVal in
            if !valueDirty { valueText = newVal }
        }
        .onChange(of: rule.name) { newVal in
            if !nameDirty { nameText = newVal }
        }
        .task(id: valueText) {
            guard !isBuiltin, valueDirty else { return }
            let target = valueText
            let trimmed = target.trimmingCharacters(in: .whitespacesAndNewlines)
            let oldTrimmed = rule.value.trimmingCharacters(in: .whitespacesAndNewlines)
            guard trimmed != oldTrimmed, !trimmed.isEmpty else { valueDirty = false; return }
            try? await Task.sleep(nanoseconds: 750_000_000)
            guard !Task.isCancelled, valueDirty, valueText == target else { return }
            var sendVal = target
            if !rule.isKeyword && rule.ignoreCase && !sendVal.hasPrefix("(?i)") {
                sendVal = "(?i)" + sendVal
            }
            let res = await appState.updatePackageRule(pkgId: pkgId, ruleId: rule.id, patch: ["value": sendVal])
            switch res {
            case .success:
                if valueText == target { valueDirty = false }
            case .failure(let error):
                valueText = rule.value
                valueDirty = false
                errorAlert = ErrorAlert(titleKey: "Dialog_ValidationError_Title", message: error.surfacedMessage)
            }
        }
        .task(id: nameText) {
            guard !isBuiltin, nameDirty else { return }
            let target = nameText
            guard target != rule.name else { nameDirty = false; return }
            try? await Task.sleep(nanoseconds: 850_000_000)
            guard !Task.isCancelled, nameDirty, nameText == target else { return }
            let res = await appState.updatePackageRule(pkgId: pkgId, ruleId: rule.id, patch: ["name": target])
            if case .success = res, nameText == target { nameDirty = false }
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
    @Environment(\.layoutDirection) private var layoutDirection
    let entry: AllowlistEntryModel

    @State private var valueText: String
    @State private var nameText: String
    @State private var valueDirty = false
    @State private var nameDirty = false

    init(entry: AllowlistEntryModel) {
        self.entry = entry
        _valueText = State(initialValue: entry.value)
        _nameText = State(initialValue: entry.name)
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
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
                    .frame(width: 54, alignment: .leading)

                TextField(LocString("Allowlist_NotePlaceholder"), text: Binding(
                    get: { nameText },
                    set: { nameText = $0; nameDirty = true }
                ))
                    .textFieldStyle(.roundedBorder)
                    .accessibilityIdentifier("allowlist.row.\(entry.id).name")

                if entry.isKeyword {
                    Button(LocString(entry.caseSensitive ? "Common_Yes" : "Common_No")) {
                        Task { _ = await appState.updateAllowlistEntry(entryId: entry.id, patch: ["case_sensitive": !entry.caseSensitive]) }
                    }
                    .help(LocString("Rules_CaseSensitiveLabel"))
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

                Button {
                    Task { _ = await appState.deleteAllowlistEntry(entryId: entry.id) }
                } label: {
                    Image(systemName: "trash")
                }
                .accessibilityLabel(Text(LocString("Dialog_RemoveButton")))
                .accessibilityIdentifier("allowlist.row.\(entry.id).delete")
            }

            TextField(LocString("Rules_ValueColumn"), text: Binding(
                get: { valueText },
                set: { valueText = $0; valueDirty = true }
            ))
                .textFieldStyle(.roundedBorder)
                .font(.system(size: 13, design: .monospaced))
                .accessibilityIdentifier("allowlist.row.\(entry.id).value")
                .environment(\.layoutDirection, entry.isKeyword ? layoutDirection : .leftToRight)
        }
        .padding(10)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(
            RoundedRectangle(cornerRadius: 6)
                .fill(Color(nsColor: .controlBackgroundColor))
                .overlay(RoundedRectangle(cornerRadius: 6).stroke(Color.secondary.opacity(0.2)))
        )
        .onChange(of: entry.value) { newVal in
            if !valueDirty { valueText = newVal }
        }
        .onChange(of: entry.name) { newVal in
            if !nameDirty { nameText = newVal }
        }
        .task(id: valueText) {
            guard valueDirty else { return }
            let target = valueText
            let trimmed = target.trimmingCharacters(in: .whitespacesAndNewlines)
            guard trimmed != entry.value.trimmingCharacters(in: .whitespacesAndNewlines), !trimmed.isEmpty else { valueDirty = false; return }
            try? await Task.sleep(nanoseconds: 750_000_000)
            guard !Task.isCancelled, valueDirty, valueText == target else { return }
            var sendVal = trimmed
            if !entry.isKeyword && entry.ignoreCase && !sendVal.hasPrefix("(?i)") {
                sendVal = "(?i)" + sendVal
            }
            let res = await appState.updateAllowlistEntry(entryId: entry.id, patch: ["value": sendVal])
            if case .success = res, valueText == target { valueDirty = false }
        }
        .task(id: nameText) {
            guard nameDirty else { return }
            let target = nameText
            guard target != entry.name else { nameDirty = false; return }
            try? await Task.sleep(nanoseconds: 850_000_000)
            guard !Task.isCancelled, nameDirty, nameText == target else { return }
            let res = await appState.updateAllowlistEntry(entryId: entry.id, patch: ["name": target])
            if case .success = res, nameText == target { nameDirty = false }
        }
    }
}

// MARK: - Local bundled package browser / restore dialog

private struct BuiltinPackagesSheet: View {
    @EnvironmentObject var appState: AppState
    @Environment(\.dismiss) private var dismiss

    @State private var items: [BuiltinCatalogPackage] = []
    @State private var query = ""
    @State private var showAll = false
    @State private var selectedIds: Set<String> = []
    @State private var expandedIds: Set<String> = []
    @State private var enableOnProfile = true
    @State private var loaded = false
    @State private var adding = false
    @State private var errorText = ""

    private var filtered: [BuiltinCatalogPackage] {
        let q = query.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        return items.filter { pkg in
            if !showAll && pkg.installed { return false }
            if q.isEmpty { return true }
            return pkg.meta.displayName.lowercased().contains(q)
                || pkg.meta.displayDescription.lowercased().contains(q)
                || pkg.meta.name.lowercased().contains(q)
        }
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text(LocString("Rules_AddBuiltinPackagesBtn"))
                .font(.title3)
                .fontWeight(.semibold)

            Picker("", selection: $showAll) {
                Text(LocString("Rules_BuiltinAvailableTab")).tag(false)
                Text(LocString("Rules_BuiltinAllTab")).tag(true)
            }
            .pickerStyle(.segmented)
            .labelsHidden()
            .frame(maxWidth: 340, alignment: .leading)
            .accessibilityIdentifier("builtin.filter")

            TextField(LocString("Rules_SearchPlaceholder"), text: $query)
                .textFieldStyle(.roundedBorder)
                .accessibilityIdentifier("builtin.search")

            ScrollView {
                LazyVStack(alignment: .leading, spacing: 8) {
                    if filtered.isEmpty {
                        Text(LocString("Rules_NoBuiltinPackagesToAdd"))
                            .foregroundStyle(.secondary)
                            .padding(.vertical, 16)
                    } else {
                        ForEach(filtered) { pkg in
                            VStack(alignment: .leading, spacing: 4) {
                                HStack(alignment: .top, spacing: 8) {
                                    Toggle(isOn: Binding(
                                        get: { selectedIds.contains(pkg.id) },
                                        set: { on in
                                            if on {
                                                selectedIds.insert(pkg.id)
                                                enableOnProfile = pkg.meta.defaultEnabled
                                            } else {
                                                selectedIds.remove(pkg.id)
                                            }
                                        }
                                    )) {
                                        VStack(alignment: .leading, spacing: 3) {
                                            Text(pkg.meta.displayName)
                                                .font(.callout)
                                                .fontWeight(.medium)
                                                .foregroundStyle(.primary)
                                            if !pkg.meta.displayDescription.isEmpty {
                                                Text(pkg.meta.displayDescription)
                                                    .font(.caption)
                                                    .foregroundStyle(.secondary)
                                            }
                                            Text(LocFormat("Rules_RuleCountFormat", String(pkg.rules.count))
                                                 + (pkg.installed ? "  |  " + LocString("Rules_BuiltinAddedBadge") : ""))
                                                .font(.caption2)
                                                .foregroundStyle(.secondary)
                                        }
                                    }
                                    .toggleStyle(.checkbox)
                                    .disabled(pkg.installed)
                                    .accessibilityIdentifier("builtin.item.\(pkg.id)")
                                    Spacer()
                                    Button(expandedIds.contains(pkg.id) ? "▾" : "▸") {
                                        if expandedIds.contains(pkg.id) {
                                            expandedIds.remove(pkg.id)
                                        } else {
                                            expandedIds.insert(pkg.id)
                                        }
                                    }
                                    .buttonStyle(.borderless)
                                    .accessibilityIdentifier("builtin.expand.\(pkg.id)")
                                }
                                if expandedIds.contains(pkg.id) {
                                    VStack(alignment: .leading, spacing: 4) {
                                        ForEach(pkg.rules) { r in
                                            Text("\(r.displayName): \(r.value)")
                                                .font(.system(size: 11, design: .monospaced))
                                                .foregroundStyle(.secondary)
                                                .textSelection(.enabled)
                                                .fixedSize(horizontal: false, vertical: true)
                                        }
                                    }
                                    .padding(.leading, 24)
                                    .padding(.bottom, 4)
                                }
                            }
                            .padding(.bottom, 4)
                            Divider()
                        }
                    }
                }
            }
            .frame(minHeight: 280, maxHeight: .infinity)

            if !errorText.isEmpty {
                Text(errorText)
                    .font(.caption)
                    .foregroundStyle(.red)
                    .fixedSize(horizontal: false, vertical: true)
            }

            HStack(spacing: 12) {
                Toggle(LocFormat("Rules_EnableOnCurrentProfileFormat", appState.selectedProfile?.alias ?? ""), isOn: $enableOnProfile)
                    .toggleStyle(.checkbox)
                    .accessibilityIdentifier("builtin.enable-on-profile")
                Spacer()
                Button(LocString("Dialog_CancelButton")) { dismiss() }
                    .accessibilityIdentifier("builtin.cancel")
                Button(LocString("HomePage_Regex_AddButton.Content")) {
                    Task { await addSelected() }
                }
                .buttonStyle(.borderedProminent)
                .disabled(selectedIds.isEmpty || adding)
                .accessibilityIdentifier("builtin.add-selected")
            }
        }
        .padding(20)
        .frame(minWidth: 640, idealWidth: 680, maxWidth: .infinity,
               minHeight: 480, idealHeight: 540, maxHeight: .infinity)
        .task {
            if loaded { return }
            loaded = true
            items = await appState.loadBuiltinCatalog()
            if let firstAvailable = items.first(where: { !$0.installed }) {
                enableOnProfile = firstAvailable.meta.defaultEnabled
            }
        }
    }

    private func addSelected() async {
        let ordered = items.map { $0.id }.filter { selectedIds.contains($0) }
        guard !ordered.isEmpty else { return }
        adding = true
        defer { adding = false }
        let res = await appState.installBuiltinPackages(ids: ordered, enableOnProfile: enableOnProfile)
        switch res {
        case .success:
            dismiss()
        case .failure(let error):
            errorText = error.surfacedMessage
        }
    }
}
