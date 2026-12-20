import Foundation

struct SupportReportClient {
    private static let session: URLSession = {
        let configuration = URLSessionConfiguration.ephemeral
        configuration.timeoutIntervalForRequest = 30
        configuration.timeoutIntervalForResource = 30
        return URLSession(configuration: configuration)
    }()

    private static func endpoint() -> String {
        ProcessInfo.processInfo.environment["AGENTREDACTOR_SUPPORT_URL"]
            ?? "https://api.agentredactor.negativestarinnovators.com/support/report"
    }

    func warmUp() async {
        let ep = Self.endpoint()
        let urlString: String
        if ep.hasSuffix("/support/report") {
            urlString = String(ep.dropLast("/support/report".count)) + "/health"
        } else {
            urlString = ep
        }
        guard let url = URL(string: urlString), let scheme = url.scheme?.lowercased(),
              ["http", "https"].contains(scheme) else { return }
        var request = URLRequest(url: url)
        request.httpMethod = "GET"
        request.timeoutInterval = 15
        _ = try? await Self.session.data(for: request)
    }

    func submit(_ report: [String: Any]) async throws -> String {
        guard let url = URL(string: Self.endpoint()), let scheme = url.scheme?.lowercased(),
              ["http", "https"].contains(scheme) else {
            throw SupportReportClientError.invalidResponse
        }
        var request = URLRequest(url: url)
        request.httpMethod = "POST"
        request.timeoutInterval = 30
        request.setValue("application/json; charset=utf-8", forHTTPHeaderField: "Content-Type")
        request.httpBody = try JSONSerialization.data(withJSONObject: report, options: [.sortedKeys])
        let (data, response) = try await Self.session.data(for: request)
        let status = (response as? HTTPURLResponse)?.statusCode ?? 0
        let object = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any]
        if status == 201, let reference = object?["reference"] as? String {
            return reference
        }
        if let message = object?["error"] as? String {
            throw SupportReportClientError.server(message)
        }
        throw SupportReportClientError.invalidResponse
    }
}

enum SupportReportClientError: Error, LocalizedError {
    case server(String)
    case invalidResponse

    var errorDescription: String? {
        switch self {
        case .server(let message): return message
        case .invalidResponse: return "The support service returned an unexpected response."
        }
    }
}
