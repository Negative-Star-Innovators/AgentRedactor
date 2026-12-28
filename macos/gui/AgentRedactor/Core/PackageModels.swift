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
            customized: dict["customized"] as? Bool ?? false)
    }

    var displayName: String {
        switch id {
        case "com.agentredactor.packs.cloud-secrets": return LocString("Rules_BuiltinPackCloudName")
        case "com.agentredactor.packs.private-keys-credentials": return LocString("Rules_BuiltinPackKeysName")
        case "com.agentredactor.packs.financial-cards-iban": return LocString("Rules_BuiltinPackFinName")
        case "com.agentredactor.packs.government-ids": return LocString("Rules_BuiltinPackGovName")
        default: return name.isEmpty ? LocString("Rules_UnnamedLabel") : name
        }
    }

    var displayDescription: String {
        switch id {
        case "com.agentredactor.packs.cloud-secrets": return LocString("Rules_BuiltinPackCloudDesc")
        case "com.agentredactor.packs.private-keys-credentials": return LocString("Rules_BuiltinPackKeysDesc")
        case "com.agentredactor.packs.financial-cards-iban": return LocString("Rules_BuiltinPackFinDesc")
        case "com.agentredactor.packs.government-ids": return LocString("Rules_BuiltinPackGovDesc")
        default: return description
        }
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
            modifiedFromDefault: dict["modifiedFromDefault"] as? Bool ?? false)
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
