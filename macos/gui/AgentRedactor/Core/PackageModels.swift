import Foundation

enum MainTab: String, Equatable {
    case proxy
    case rules
    case aiDetection
    case test
    case activity
    case settings
}

/// In-memory proxy connection draft kept on AppState (non-published storage)
/// so switching tabs or language (which re-creates views) never loses edits.
struct ProxyDraftState {
    var profileID: String
    var alias: String
    var portText: String
    var upstreamUrl: String
    var apiKey: String
    var apiKeyLoaded: Bool = false
    var lastFetchedKey: String? = nil
}

struct I18nLabelEntry: Equatable {
    var name: String
    var description: String
    var isDefault: Bool
}

struct I18nLabels: Equatable {
    var entries: [String: I18nLabelEntry]

    static func fromJSON(_ raw: Any?) -> I18nLabels? {
        guard let map = raw as? [String: Any], !map.isEmpty else { return nil }
        var out: [String: I18nLabelEntry] = [:]
        for (tag, value) in map {
            guard let entry = value as? [String: Any] else { continue }
            out[tag] = I18nLabelEntry(
                name: entry["name"] as? String ?? "",
                description: entry["description"] as? String ?? "",
                isDefault: entry["default"] as? Bool ?? false)
        }
        return out.isEmpty ? nil : I18nLabels(entries: out)
    }

    func label(_ field: String) -> String {
        let tag = LocalizationManager.shared.effectiveTag
        func read(_ t: String) -> String {
            guard let e = entries[t] else { return "" }
            return field == "name" ? e.name : e.description
        }
        var s = read(tag)
        if !s.isEmpty { return s }
        if let dash = tag.firstIndex(of: "-") {
            s = read(String(tag[..<dash]))
            if !s.isEmpty { return s }
        }
        for (_, e) in entries where e.isDefault {
            let v = field == "name" ? e.name : e.description
            if !v.isEmpty { return v }
        }
        return ""
    }
}

struct RulePackageMeta: Identifiable, Equatable {
    var id: String
    var name: String
    var description: String
    var version: String
    var builtin: Bool
    var defaultEnabled: Bool
    var ruleCount: Int
    var enabledProfileCount: Int
    var enabledForProfile: Bool
    var customized: Bool
    var i18n: I18nLabels? = nil

    static func fromJSON(_ raw: Any?) -> RulePackageMeta? {
        guard let dict = raw as? [String: Any], let id = dict["id"] as? String else { return nil }
        return RulePackageMeta(
            id: id,
            name: dict["name"] as? String ?? "",
            description: dict["description"] as? String ?? "",
            version: dict["version"] as? String ?? "1.0.0",
            builtin: dict["builtin"] as? Bool ?? false,
            defaultEnabled: dict["defaultEnabled"] as? Bool ?? true,
            ruleCount: dict["ruleCount"] as? Int ?? 0,
            enabledProfileCount: dict["enabledProfileCount"] as? Int ?? 0,
            enabledForProfile: dict["enabledForProfile"] as? Bool ?? false,
            customized: dict["customized"] as? Bool ?? false,
            i18n: I18nLabels.fromJSON(dict["i18n"]))
    }

    var displayName: String {
        if let i18n, !i18n.label("name").isEmpty { return i18n.label("name") }
        if id == "user.custom.default" && name == "Custom rules" { return LocString("Rules_CustomRulesName") }
        return name.isEmpty ? LocString("Rules_UnnamedLabel") : name
    }

    var displayDescription: String {
        if let i18n {
            let d = i18n.label("description")
            if !d.isEmpty { return d }
        }
        return description
    }
}

struct BuiltinCatalogPackage: Identifiable, Equatable {
    var id: String { meta.id }
    var meta: RulePackageMeta
    var installed: Bool
    var rules: [PackRuleItem]

    static func fromJSON(_ raw: Any?) -> BuiltinCatalogPackage? {
        guard let dict = raw as? [String: Any], let meta = RulePackageMeta.fromJSON(dict) else { return nil }
        let rules = (dict["rules"] as? [Any] ?? []).compactMap(PackRuleItem.fromJSON)
        return BuiltinCatalogPackage(meta: meta, installed: dict["installed"] as? Bool ?? false, rules: rules)
    }
}

struct PackRuleItem: Identifiable, Equatable {
    var id: String
    var packageId: String
    var type: String
    var value: String
    var name: String
    var enabled: Bool
    var enabledForProfile: Bool
    var caseSensitive: Bool
    var wholeWord: Bool
    var modifiedFromDefault: Bool
    var i18n: I18nLabels? = nil

    var displayName: String {
        if let i18n, !i18n.label("name").isEmpty { return i18n.label("name") }
        return name
    }

    var isKeyword: Bool { type == "keyword" }
    var ignoreCase: Bool { value.trimmingCharacters(in: .whitespaces).hasPrefix("(?i)") }

    static func fromJSON(_ raw: Any?) -> PackRuleItem? {
        guard let dict = raw as? [String: Any], let id = dict["id"] as? String else { return nil }
        let enabled = dict["enabled"] as? Bool ?? true
        return PackRuleItem(
            id: id,
            packageId: dict["packageId"] as? String ?? "",
            type: dict["type"] as? String ?? "keyword",
            value: dict["value"] as? String ?? "",
            name: dict["name"] as? String ?? "",
            enabled: enabled,
            enabledForProfile: dict["enabledForProfile"] as? Bool ?? enabled,
            caseSensitive: dict["case_sensitive"] as? Bool ?? true,
            wholeWord: dict["whole_word"] as? Bool ?? false,
            modifiedFromDefault: dict["modifiedFromDefault"] as? Bool ?? false,
            i18n: I18nLabels.fromJSON(dict["i18n"]))
    }
}

struct AllowlistEntryModel: Identifiable, Equatable {
    var id: String
    var type: String
    var value: String
    var name: String
    var enabled: Bool
    var caseSensitive: Bool
    var wholeWord: Bool

    var isKeyword: Bool { type == "keyword" }
    var ignoreCase: Bool { value.trimmingCharacters(in: .whitespaces).hasPrefix("(?i)") }

    static func fromJSON(_ raw: Any?) -> AllowlistEntryModel? {
        guard let dict = raw as? [String: Any], let id = dict["id"] as? String else { return nil }
        return AllowlistEntryModel(
            id: id,
            type: dict["type"] as? String ?? "keyword",
            value: dict["value"] as? String ?? "",
            name: dict["name"] as? String ?? "",
            enabled: dict["enabled"] as? Bool ?? true,
            caseSensitive: dict["case_sensitive"] as? Bool ?? false,
            wholeWord: dict["whole_word"] as? Bool ?? true)
    }
}

struct AllowlistModel: Equatable {
    var enabled: Bool
    var entries: [AllowlistEntryModel]
}

struct PackageImportPreview {
    var packageName: String
    var ruleCount: Int
    var conflict: String
    var existingName: String
}

struct DryRunSummary {
    var redactedText: String
    var redactionCount: Int
    var allowlistedCount: Int
    var detailLines: [String]
}
