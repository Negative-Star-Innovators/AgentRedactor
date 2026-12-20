import Foundation

struct SupportLogEntry: Identifiable, Equatable {
    let id: String
    let timestamp: String
    let session: String
    let summary: String
    let details: String

    static func fromJSON(_ raw: Any?) -> SupportLogEntry? {
        guard let dict = raw as? [String: Any],
              dict["sensitivity"] as? String == "shareable",
              let id = dict["id"] as? String,
              let timestamp = dict["timestamp"] as? String,
              let session = dict["session"] as? String,
              let summary = dict["summary"] as? String,
              let details = dict["details"] as? String,
              ["current", "previous"].contains(session) else { return nil }
        return SupportLogEntry(id: id, timestamp: timestamp, session: session, summary: summary, details: details)
    }

    var json: [String: Any] {
        [
            "id": id,
            "timestamp": timestamp,
            "session": session,
            "summary": summary,
            "details": details,
            "sensitivity": "shareable",
        ]
    }
}

struct SupportBuildMetadata {
    let appVersion: String
    let engineVersion: String
    let osVersion: String
    let arch: String
    let channel: String
    let package: String

    static func current(engineVersion: String) -> SupportBuildMetadata {
        let reportedEngineVersion = engineVersion.isEmpty ? "unavailable" : engineVersion
        #if APPSTORE
        let channel = "app-store"
        let package = "pkg"
        #elseif SELFRELEASE
        let channel = "self-release"
        let package = "dmg"
        #else
        let channel = "development"
        let package = "development"
        #endif
        #if arch(arm64)
        let arch = "arm64"
        #else
        let arch = "x64"
        #endif
        return SupportBuildMetadata(
            appVersion: Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "dev",
            engineVersion: reportedEngineVersion,
            osVersion: ProcessInfo.processInfo.operatingSystemVersionString,
            arch: arch,
            channel: channel,
            package: package)
    }

    var json: [String: Any] {
        [
            "appVersion": appVersion,
            "engineVersion": engineVersion,
            "os": "macos",
            "osVersion": osVersion,
            "arch": arch,
            "channel": channel,
            "package": package,
        ]
    }

    var displayText: String {
        "App version: \(appVersion)\nEngine version: \(engineVersion)\nOS: macOS \(osVersion)\nArchitecture: \(arch)\nChannel: \(channel)\nPackage: \(package)"
    }
}
