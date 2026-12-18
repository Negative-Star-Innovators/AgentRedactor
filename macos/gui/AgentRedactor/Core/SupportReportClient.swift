import Foundation

struct SupportReportClient {
    func submit(_ report: [String: Any]) async throws -> String {
        let endpoint = ProcessInfo.processInfo.environment["AGENTREDACTOR_SUPPORT_URL"]
            ?? "https://api.agentredactor.negativestarinnovators.com/support/report"
        guard let url = URL(string: endpoint), let scheme = url.scheme?.lowercased(),
              ["http", "https"].contains(scheme) else {
            throw SupportReportClientError.invalidResponse
        }
        var request = URLRequest(url: url)
        request.httpMethod = "POST"
        request.timeoutInterval = 15
        request.setValue("application/json; charset=utf-8", forHTTPHeaderField: "Content-Type")
        request.httpBody = try JSONSerialization.data(withJSONObject: report, options: [.sortedKeys])
        let configuration = URLSessionConfiguration.ephemeral
        configuration.timeoutIntervalForRequest = 15
        configuration.timeoutIntervalForResource = 15
        let session = URLSession(configuration: configuration)
        defer { session.finishTasksAndInvalidate() }
        let (data, response) = try await session.data(for: request)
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
