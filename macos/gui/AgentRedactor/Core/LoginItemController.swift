import Foundation
import ServiceManagement

struct LoginItemReconciliation {
    enum Action: Equatable {
        case none
        case register
        case unregister
        case persistDisabled
    }

    static func action(
        storeBuild: Bool,
        settingEnabled: Bool,
        serviceStatus: SMAppService.Status,
        previouslyEnabled: Bool?
    ) -> Action {
        if previouslyEnabled == true,
           serviceStatus == .notRegistered,
           settingEnabled {
            return .persistDisabled
        }
        if settingEnabled {
            guard !storeBuild,
                  serviceStatus == .notRegistered || serviceStatus == .notFound else { return .none }
            return .register
        }
        return serviceStatus == .enabled ? .unregister : .none
    }
}

enum LoginItemPreferences {
    private static let storePromptShownKey = "MacStoreOpenAtLoginPromptShown"
    private static let previouslyEnabledKey = "MacLoginItemPreviouslyEnabled"

    static var storePromptShown: Bool {
        UserDefaults.standard.bool(forKey: storePromptShownKey)
    }

    static func markStorePromptShown() {
        UserDefaults.standard.set(true, forKey: storePromptShownKey)
    }

    static var previouslyEnabled: Bool? {
        guard UserDefaults.standard.object(forKey: previouslyEnabledKey) != nil else { return nil }
        return UserDefaults.standard.bool(forKey: previouslyEnabledKey)
    }

    static func record(_ status: SMAppService.Status) {
        switch status {
        case .enabled:
            UserDefaults.standard.set(true, forKey: previouslyEnabledKey)
        case .notRegistered:
            UserDefaults.standard.set(false, forKey: previouslyEnabledKey)
        default:
            break
        }
    }
}
