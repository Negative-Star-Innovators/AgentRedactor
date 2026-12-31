import AppKit
import ApplicationServices
import Foundation

enum HelperError: LocalizedError {
    case invalidArguments
    case accessibilityDenied
    case elementNotFound(String)
    case actionFailed(String, AXError)

    var errorDescription: String? {
        switch self {
        case .invalidArguments:
            return "Invalid helper arguments"
        case .accessibilityDenied:
            return "Accessibility permission is required for the test helper"
        case .elementNotFound(let description):
            return "Accessibility element not found: \(description)"
        case .actionFailed(let description, let error):
            return "\(description) failed with AXError \(error.rawValue)"
        }
    }
}

func attribute(_ element: AXUIElement, _ name: String) -> AnyObject? {
    var value: CFTypeRef?
    guard AXUIElementCopyAttributeValue(element, name as CFString, &value) == .success else {
        return nil
    }
    return value
}

func children(_ element: AXUIElement) -> [AXUIElement] {
    (attribute(element, kAXChildrenAttribute) as? [AXUIElement]) ?? []
}

func windows(_ application: AXUIElement) -> [AXUIElement] {
    (attribute(application, kAXWindowsAttribute) as? [AXUIElement]) ?? []
}

func searchRoots(_ application: AXUIElement) -> [AXUIElement] {
    children(application).filter {
        attribute($0, kAXRoleAttribute) as? String != "AXMenuBar"
    }
}

func application(pid: pid_t) -> AXUIElement {
    AXUIElementCreateApplication(pid)
}

func walk(_ element: AXUIElement, _ visit: (AXUIElement) -> Void) {
    visit(element)
    for child in children(element) {
        walk(child, visit)
    }
}

func find(_ roots: [AXUIElement], matching predicate: (AXUIElement) -> Bool) -> AXUIElement? {
    for root in roots {
        var found: AXUIElement?
        walk(root) { element in
            if found == nil && predicate(element) {
                found = element
            }
        }
        if let found { return found }
    }
    return nil
}

func findIdentifier(_ pid: pid_t, _ identifier: String) -> AXUIElement? {
    find(searchRoots(application(pid: pid))) { element in
        attribute(element, kAXIdentifierAttribute) as? String == identifier
    }
}

func plainString(_ raw: AnyObject?) -> String {
    if let s = raw as? String { return s }
    if let a = raw as? NSAttributedString { return a.string }
    return ""
}

func checkboxValue(_ element: AXUIElement) -> Bool? {
    guard let v = attribute(element, kAXValueAttribute) else { return nil }
    if let n = v as? NSNumber { return n.boolValue }
    return nil
}

func elementCenter(_ element: AXUIElement) -> CGPoint? {
    guard let posObj = attribute(element, kAXPositionAttribute),
          let sizeObj = attribute(element, kAXSizeAttribute) else { return nil }
    var pos = CGPoint.zero
    var size = CGSize.zero
    guard AXValueGetValue(posObj as! AXValue, .cgPoint, &pos),
          AXValueGetValue(sizeObj as! AXValue, .cgSize, &size) else { return nil }
    return CGPoint(x: pos.x + size.width / 2, y: pos.y + size.height / 2)
}

func fallbackMouseClick(_ element: AXUIElement, _ description: String) throws {
    _ = AXUIElementPerformAction(element, "AXScrollToVisible" as CFString)
    var pid: pid_t = 0
    AXUIElementGetPid(element, &pid)
    if pid > 0 {
        NSRunningApplication(processIdentifier: pid)?.activate(options: [.activateAllWindows])
    }
    Thread.sleep(forTimeInterval: 0.2)
    guard let center = elementCenter(element) else {
        throw HelperError.actionFailed(description, AXError(rawValue: -25200)!)
    }
    let src = CGEventSource(stateID: .hidSystemState)
    guard let down = CGEvent(mouseEventSource: src, mouseType: .leftMouseDown, mouseCursorPosition: center, mouseButton: .left),
          let up = CGEvent(mouseEventSource: src, mouseType: .leftMouseUp, mouseCursorPosition: center, mouseButton: .left) else {
        throw HelperError.actionFailed(description, AXError(rawValue: -25200)!)
    }
    down.post(tap: .cghidEventTap)
    Thread.sleep(forTimeInterval: 0.06)
    up.post(tap: .cghidEventTap)
}

func press(_ element: AXUIElement, _ description: String) throws {
    _ = AXUIElementPerformAction(element, "AXScrollToVisible" as CFString)
    Thread.sleep(forTimeInterval: 0.08)
    let result = AXUIElementPerformAction(element, kAXPressAction as CFString)
    if result == .success { return }
    try fallbackMouseClick(element, description)
}

func coreAuthApplication() -> AXUIElement? {
    let process = NSWorkspace.shared.runningApplications.first {
        $0.localizedName == "coreautha" || $0.bundleIdentifier == "com.apple.coreautha"
    }
    guard let pid = process?.processIdentifier else { return nil }
    return application(pid: pid)
}

func requireAccessibility() throws {
    guard AXIsProcessTrusted() else { throw HelperError.accessibilityDenied }
}

func activate(_ pid: pid_t) throws {
    guard let process = NSRunningApplication(processIdentifier: pid) else {
        throw HelperError.elementNotFound("process \(pid)")
    }
    process.activate(options: [.activateAllWindows])
}

func submitAuth() throws {
    guard let auth = coreAuthApplication(), let password = readLine(strippingNewline: true) else {
        throw HelperError.elementNotFound("Apple authentication window")
    }
    var pid: pid_t = 0
    AXUIElementGetPid(auth, &pid)
    try activate(pid)
    Thread.sleep(forTimeInterval: 0.1)

    let source = CGEventSource(stateID: .hidSystemState)
    for scalar in password.unicodeScalars {
        var units = Array(String(scalar).utf16)
        let down = CGEvent(keyboardEventSource: source, virtualKey: 0, keyDown: true)
        down?.keyboardSetUnicodeString(stringLength: units.count, unicodeString: &units)
        down?.postToPid(pid)
        let up = CGEvent(keyboardEventSource: source, virtualKey: 0, keyDown: false)
        up?.keyboardSetUnicodeString(stringLength: units.count, unicodeString: &units)
        up?.postToPid(pid)
        Thread.sleep(forTimeInterval: 0.01)
    }
    let returnDown = CGEvent(keyboardEventSource: source, virtualKey: 36, keyDown: true)
    returnDown?.postToPid(pid)
    let returnUp = CGEvent(keyboardEventSource: source, virtualKey: 36, keyDown: false)
    returnUp?.postToPid(pid)
}

func run(_ arguments: [String]) throws {
    guard arguments.count >= 2 else { throw HelperError.invalidArguments }
    try requireAccessibility()
    let command = arguments[1]
    var pid: pid_t = 0
    if ["wait-window", "window-count", "activate", "click", "click-mouse", "click-title", "set-text", "get-text", "select-popup", "set-checked", "exists", "close-window", "dump", "rect", "title"].contains(command) {
        guard arguments.count >= 3, let parsed = Int32(arguments[2]) else {
            throw HelperError.invalidArguments
        }
        pid = parsed
    }

    switch command {
    case "wait-window":
        let deadline = Date().addingTimeInterval(30)
        while Date() < deadline {
            if !windows(application(pid: pid)).isEmpty { return }
            Thread.sleep(forTimeInterval: 0.2)
        }
        throw HelperError.elementNotFound("main window")
    case "window-count":
        print(windows(application(pid: pid)).count)
    case "dump":
        for root in searchRoots(application(pid: pid)) {
            walk(root) { element in
                let role = attribute(element, kAXRoleAttribute) as? String ?? "?"
                let subrole = attribute(element, kAXSubroleAttribute) as? String ?? ""
                let enabled = (attribute(element, "AXEnabled") as? NSNumber)?.boolValue ?? true
                let title = attribute(element, kAXTitleAttribute) as? String ?? ""
                let identifier = attribute(element, kAXIdentifierAttribute) as? String ?? ""
                let description = attribute(element, kAXDescriptionAttribute) as? String ?? ""
                var text = ""
                if role == "AXStaticText", let raw = attribute(element, kAXValueAttribute) {
                    if let value = raw as? String {
                        text = value
                    } else if let value = raw as? NSAttributedString {
                        text = value.string
                    } else {
                        text = String(describing: raw)
                    }
                }
                print("\(role) sub=\(subrole) enabled=\(enabled) title=\(title) id=\(identifier) description=\(description) value=\(text)")
            }
        }
    case "activate":
        try activate(pid)
    case "click":
        guard arguments.count == 4 else { throw HelperError.invalidArguments }
        try activate(pid)
        guard let element = findIdentifier(pid, arguments[3]) else {
            throw HelperError.elementNotFound(arguments[3])
        }
        try press(element, arguments[3])
    case "click-mouse":
        guard arguments.count == 4 else { throw HelperError.invalidArguments }
        try activate(pid)
        guard let element = findIdentifier(pid, arguments[3]) else {
            throw HelperError.elementNotFound(arguments[3])
        }
        try fallbackMouseClick(element, arguments[3])
    case "set-checked":
        guard arguments.count == 5, let desired = Bool(arguments[4]) else {
            throw HelperError.invalidArguments
        }
        try activate(pid)
        Thread.sleep(forTimeInterval: 0.2)
        let targetValue: CFTypeRef = desired ? (true as CFTypeRef) : (false as CFTypeRef)
        var matched = false
        for attempt in 0..<6 {
            guard let element = findIdentifier(pid, arguments[3]) else {
                throw HelperError.elementNotFound(arguments[3])
            }
            if checkboxValue(element) == desired {
                matched = true
                break
            }
            _ = AXUIElementPerformAction(element, "AXScrollToVisible" as CFString)
            Thread.sleep(forTimeInterval: 0.15)
            var settable: DarwinBoolean = false
            if attempt < 3,
               AXUIElementIsAttributeSettable(element, kAXValueAttribute as CFString, &settable) == .success,
               settable.boolValue {
                _ = AXUIElementSetAttributeValue(element, kAXValueAttribute as CFString, targetValue)
            } else {
                _ = AXUIElementPerformAction(element, kAXPressAction as CFString)
            }
            Thread.sleep(forTimeInterval: 0.25)
        }
        guard matched else {
            throw HelperError.actionFailed(arguments[3], AXError(rawValue: -25200)!)
        }
        print("OK")
    case "click-title":
        guard arguments.count == 4 else { throw HelperError.invalidArguments }
        try activate(pid)
        let roots = searchRoots(application(pid: pid))
        let buttonMatch = find(roots, matching: {
            attribute($0, kAXRoleAttribute) as? String == "AXButton" &&
                attribute($0, kAXTitleAttribute) as? String == arguments[3]
        })
        let anyMatch = buttonMatch ?? find(roots, matching: {
            attribute($0, kAXTitleAttribute) as? String == arguments[3]
        })
        guard let element = anyMatch else {
            throw HelperError.elementNotFound(arguments[3])
        }
        try press(element, arguments[3])
    case "get-text":
        guard arguments.count == 4, let element = findIdentifier(pid, arguments[3]) else {
            throw HelperError.elementNotFound(arguments.count == 4 ? arguments[3] : "identifier")
        }
        print(attribute(element, kAXValueAttribute) as? String ?? "")
    case "rect":
        guard arguments.count == 4, let element = findIdentifier(pid, arguments[3]),
              let posObj = attribute(element, kAXPositionAttribute),
              let sizeObj = attribute(element, kAXSizeAttribute) else {
            throw HelperError.elementNotFound("rect")
        }
        var pos = CGPoint.zero
        var size = CGSize.zero
        guard AXValueGetValue(posObj as! AXValue, .cgPoint, &pos),
              AXValueGetValue(sizeObj as! AXValue, .cgSize, &size) else {
            throw HelperError.invalidArguments
        }
        print("\(Int(pos.x)),\(Int(pos.y)),\(Int(size.width)),\(Int(size.height))")
    case "title":
        guard arguments.count == 4, let element = findIdentifier(pid, arguments[3]) else {
            throw HelperError.elementNotFound("title")
        }
        var candidates: [String] = [
            plainString(attribute(element, kAXTitleAttribute)),
            plainString(attribute(element, kAXDescriptionAttribute))
        ]
        walk(element) { node in
            if attribute(node, kAXRoleAttribute) as? String == "AXStaticText" {
                candidates.append(plainString(attribute(node, kAXValueAttribute)))
                candidates.append(plainString(attribute(node, kAXTitleAttribute)))
            }
        }
        let best = candidates.first(where: { !$0.isEmpty && $0 != "selected" && $0 != "unselected" }) ?? ""
        print(best)
    case "set-text":
        guard arguments.count == 5, let element = findIdentifier(pid, arguments[3]) else {
            throw HelperError.elementNotFound(arguments.count >= 4 ? arguments[3] : "identifier")
        }
        try activate(pid)
        let status = AXUIElementSetAttributeValue(element, kAXFocusedAttribute as CFString, true as CFTypeRef)
        guard status == .success else { throw HelperError.actionFailed("Focus text field", status) }
        Thread.sleep(forTimeInterval: 0.1)
        let source = CGEventSource(stateID: .hidSystemState)
        for scalar in arguments[4].unicodeScalars {
            var units = Array(String(scalar).utf16)
            let down = CGEvent(keyboardEventSource: source, virtualKey: 0, keyDown: true)
            down?.keyboardSetUnicodeString(stringLength: units.count, unicodeString: &units)
            down?.postToPid(pid)
            let up = CGEvent(keyboardEventSource: source, virtualKey: 0, keyDown: false)
            up?.keyboardSetUnicodeString(stringLength: units.count, unicodeString: &units)
            up?.postToPid(pid)
            Thread.sleep(forTimeInterval: 0.01)
        }
        Thread.sleep(forTimeInterval: 0.1)
    case "select-popup":
        guard arguments.count == 5, let popup = findIdentifier(pid, arguments[3]) else {
            throw HelperError.elementNotFound(arguments.count >= 4 ? arguments[3] : "identifier")
        }
        try press(popup, arguments[3])
        Thread.sleep(forTimeInterval: 0.3)
        let app = application(pid: pid)
        guard let item = find([app], matching: {
            attribute($0, kAXRoleAttribute) as? String == "AXMenuItem" &&
                attribute($0, kAXTitleAttribute) as? String == arguments[4]
        }) else {
            throw HelperError.elementNotFound(arguments[4])
        }
        try press(item, arguments[4])
    case "exists":
        guard arguments.count == 4 else { throw HelperError.invalidArguments }
        print(findIdentifier(pid, arguments[3]) != nil)
    case "close-window":
        guard let close = find(windows(application(pid: pid)), matching: {
            attribute($0, kAXSubroleAttribute) as? String == "AXCloseButton"
        }) else {
            throw HelperError.elementNotFound("window close button")
        }
        try press(close, "Close window")
    case "auth-count":
        print(coreAuthApplication().map { windows($0).count } ?? 0)
    case "cancel-auth":
        guard let auth = coreAuthApplication(), let cancel = find(windows(auth), matching: {
            attribute($0, kAXTitleAttribute) as? String == "Cancel"
        }) else {
            throw HelperError.elementNotFound("Apple authentication Cancel button")
        }
        try press(cancel, "Cancel authentication")
    case "submit-auth":
        try submitAuth()
    default:
        throw HelperError.invalidArguments
    }
}

do {
    try run(CommandLine.arguments)
} catch {
    FileHandle.standardError.write(Data((error.localizedDescription + "\n").utf8))
    exit(1)
}
