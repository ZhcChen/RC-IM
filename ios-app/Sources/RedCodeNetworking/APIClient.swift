import Foundation
import RedCodeCore

public protocol HTTPTransport: Sendable {
    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse)
}

public struct URLSessionHTTPTransport: HTTPTransport {
    /// nil 表示每次请求取 `HTTPSessionDefaults.current()`（未注入时即 `URLSession.shared`）。
    private let session: URLSession?

    /// 固定使用指定会话。
    public init(session: URLSession) {
        self.session = session
    }

    /// 使用默认会话（`HTTPSessionDefaults`，未注入时为 `URLSession.shared`）。
    public init() {
        self.session = nil
    }

    /// 本次请求实际使用的会话。
    var resolvedSession: URLSession { session ?? HTTPSessionDefaults.current() }

    public func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        let (data, response) = try await resolvedSession.data(for: request)
        guard let httpResponse = response as? HTTPURLResponse else {
            throw NetworkFailure(kind: .invalidResponse, message: "响应不是 HTTPURLResponse")
        }
        return (data, httpResponse)
    }
}

public actor APIClient {
    /// 告知服务端错误文案语言的请求头（T051）：取值随界面语言变化，中文界面 `zh`，其余 `es`
    /// （见 `ServerMessageLanguage`）；组合根注入的同名额外头仍可覆盖。
    public static let appLanguageHeaderName = "X-App-Lang"
    public static var appLanguageHeaderValue: String { ServerMessageLanguage.current }

    private let environment: RedCodeEnvironment
    private let transport: any HTTPTransport
    private let encoder: JSONEncoder
    private let decoder: JSONDecoder
    private let requestLog: NetworkRequestLog?
    private let clientVersion: ClientVersionInfo
    private let upgradeSignal: ClientUpgradeSignal?

    public init(
        environment: RedCodeEnvironment,
        transport: any HTTPTransport = URLSessionHTTPTransport(),
        encoder: JSONEncoder = JSONEncoder(),
        decoder: JSONDecoder = JSONDecoder(),
        requestLog: NetworkRequestLog? = .shared,
        clientVersion: ClientVersionInfo = .current,
        upgradeSignal: ClientUpgradeSignal? = .shared
    ) {
        self.upgradeSignal = upgradeSignal
        self.environment = environment
        self.transport = transport
        self.requestLog = requestLog
        self.clientVersion = clientVersion
        self.encoder = encoder
        self.decoder = decoder
    }

    public func get<Response: Decodable & Sendable>(
        _ endpoint: APIEndpoint,
        bearerToken: String? = nil,
        as responseType: Response.Type = Response.self
    ) async throws -> Response {
        try await send(endpoint, bearerToken: bearerToken, bodyData: nil, as: responseType)
    }

    public func post<Body: Encodable & Sendable, Response: Decodable & Sendable>(
        _ endpoint: APIEndpoint,
        body: Body,
        bearerToken: String? = nil,
        as responseType: Response.Type = Response.self
    ) async throws -> Response {
        let data = try encoder.encode(body)
        return try await send(endpoint, bearerToken: bearerToken, bodyData: data, as: responseType)
    }

    public func post<Response: Decodable & Sendable>(
        _ endpoint: APIEndpoint,
        bearerToken: String? = nil,
        as responseType: Response.Type = Response.self
    ) async throws -> Response {
        try await send(endpoint, bearerToken: bearerToken, bodyData: nil, as: responseType)
    }

    public func postNoResponse<Body: Encodable & Sendable>(
        _ endpoint: APIEndpoint,
        body: Body,
        bearerToken: String? = nil
    ) async throws {
        let data = try encoder.encode(body)
        try await sendNoResponse(endpoint, bearerToken: bearerToken, bodyData: data)
    }

    public func postNoResponse(
        _ endpoint: APIEndpoint,
        bearerToken: String? = nil
    ) async throws {
        try await sendNoResponse(endpoint, bearerToken: bearerToken, bodyData: nil)
    }

    public func patch<Body: Encodable & Sendable, Response: Decodable & Sendable>(
        _ endpoint: APIEndpoint,
        body: Body,
        bearerToken: String? = nil,
        as responseType: Response.Type = Response.self
    ) async throws -> Response {
        let data = try encoder.encode(body)
        return try await send(endpoint, bearerToken: bearerToken, bodyData: data, as: responseType)
    }

    public func patchNoResponse<Body: Encodable & Sendable>(
        _ endpoint: APIEndpoint,
        body: Body,
        bearerToken: String? = nil
    ) async throws {
        let data = try encoder.encode(body)
        try await sendNoResponse(endpoint, bearerToken: bearerToken, bodyData: data)
    }

    public func put<Body: Encodable & Sendable, Response: Decodable & Sendable>(
        _ endpoint: APIEndpoint,
        body: Body,
        bearerToken: String? = nil,
        as responseType: Response.Type = Response.self
    ) async throws -> Response {
        let data = try encoder.encode(body)
        return try await send(endpoint, bearerToken: bearerToken, bodyData: data, as: responseType)
    }

    /// 无请求体、无响应体的 PUT（幂等开关类接口，如 `PUT /rooms/{id}/marked-unread`）。
    public func putNoResponse(
        _ endpoint: APIEndpoint,
        bearerToken: String? = nil
    ) async throws {
        try await sendNoResponse(endpoint, bearerToken: bearerToken, bodyData: nil)
    }

    public func delete<Response: Decodable & Sendable>(
        _ endpoint: APIEndpoint,
        bearerToken: String? = nil,
        as responseType: Response.Type = Response.self
    ) async throws -> Response {
        try await send(endpoint, bearerToken: bearerToken, bodyData: nil, as: responseType)
    }

    public func deleteNoResponse(
        _ endpoint: APIEndpoint,
        bearerToken: String? = nil
    ) async throws {
        try await sendNoResponse(endpoint, bearerToken: bearerToken, bodyData: nil)
    }

    private func send<Response: Decodable & Sendable>(
        _ endpoint: APIEndpoint,
        bearerToken: String?,
        bodyData: Data?,
        as responseType: Response.Type
    ) async throws -> Response {
        let data = try await sendData(endpoint, bearerToken: bearerToken, bodyData: bodyData)
        do {
            return try decoder.decode(responseType, from: data)
        } catch {
            throw NetworkFailure(kind: .decoding, message: "响应解析失败")
        }
    }

    private func sendNoResponse(
        _ endpoint: APIEndpoint,
        bearerToken: String?,
        bodyData: Data?
    ) async throws {
        _ = try await sendData(endpoint, bearerToken: bearerToken, bodyData: bodyData)
    }

    /// 发送请求；带令牌的请求收到 401（令牌类错误）时经 `environment.accessTokenRecovery` 换新令牌并**只重试一次**
    /// （018 T091）。重试仍失败直接抛出，不再进入恢复，避免死循环；恢复失败（刷新被拒）抛出原 401。
    private func sendData(
        _ endpoint: APIEndpoint,
        bearerToken: String?,
        bodyData: Data?
    ) async throws -> Data {
        do {
            return try await performRequest(endpoint, bearerToken: bearerToken, bodyData: bodyData)
        } catch let failure as NetworkFailure {
            guard let recovery = environment.accessTokenRecovery,
                  let bearerToken, !bearerToken.isEmpty,
                  Self.isRecoverableTokenRejection(failure) else {
                throw failure
            }
            let rejection = AccessTokenRejection(
                rejectedToken: bearerToken,
                serverCode: failure.serverCode,
                message: failure.message
            )
            guard let freshToken = await recovery.recover(rejection) else {
                throw failure
            }
            AppLog.info("http", "retry \(endpoint.method.rawValue.uppercased()) path=\(LogRedactor.pathTemplate(endpoint.path)) after token refresh")
            return try await performRequest(endpoint, bearerToken: freshToken, bodyData: bodyData)
        }
    }

    /// 401 且属于访问令牌失效（中间件裸 401 无业务码、40001 未授权 / 已删除账号、40002 无效令牌、40003 令牌过期）。
    /// 40004 账号或密码错误等业务 401 不触发刷新。
    static func isRecoverableTokenRejection(_ failure: NetworkFailure) -> Bool {
        guard failure.statusCode == 401, failure.kind == .unauthorized else { return false }
        guard let code = failure.serverCode else { return true }
        return tokenRejectionCodes.contains(code)
    }

    static let tokenRejectionCodes: Set<Int> = [40001, 40002, 40003]

    private func performRequest(
        _ endpoint: APIEndpoint,
        bearerToken: String?,
        bodyData: Data?
    ) async throws -> Data {
        let url = try endpoint.url(in: environment)
        var request = URLRequest(url: url)
        request.httpMethod = endpoint.method.rawValue
        request.setValue("application/json", forHTTPHeaderField: "Accept")
        request.setValue(Self.appLanguageHeaderValue, forHTTPHeaderField: Self.appLanguageHeaderName)
        // 011 FR-052：版本上报头（X-Client-Platform/Version/Build）。
        clientVersion.apply(to: &request)
        // 组合根注入的额外头（桌面端编译版本头，018 T036）；iOS 为空。
        for (name, value) in environment.additionalHTTPHeaders {
            request.setValue(value, forHTTPHeaderField: name)
        }
        if let bodyData {
            request.httpBody = bodyData
            request.setValue("application/json", forHTTPHeaderField: "Content-Type")
        }
        if let bearerToken, !bearerToken.isEmpty {
            request.setValue("Bearer \(bearerToken)", forHTTPHeaderField: "Authorization")
        }

        let started = DispatchTime.now().uptimeNanoseconds
        let dataAndResponse: (Data, HTTPURLResponse)
        do {
            dataAndResponse = try await transport.data(for: request)
        } catch {
            let failure = (error as? NetworkFailure) ?? NetworkFailure.transport(error)
            recordRequest(endpoint: endpoint, url: url, status: nil, category: failure.kind.rawValue, since: started)
            throw failure
        }
        let (data, response) = dataAndResponse
        guard (200...299).contains(response.statusCode) else {
            // 426 / code=42601 映射为 `NetworkFailureKind.upgradeRequired`（并通过 `ClientUpgradeSignal` 通知强制更新页）；
            // 业务错误码同时保留在 `serverCode`（如 40305 群成员资料受限）。
            let failure = NetworkFailure.http(
                statusCode: response.statusCode,
                message: errorMessage(from: data) ?? "HTTP \(response.statusCode)",
                serverCode: Self.errorCode(from: data),
                retryAfterSeconds: NetworkFailure.retryAfterSeconds(header: response.value(forHTTPHeaderField: "Retry-After")),
                errorPayload: Self.errorPayload(from: data)
            )
            if failure.isClientUpgradeRequired { upgradeSignal?.raise() }
            recordRequest(
                endpoint: endpoint,
                url: url,
                status: response.statusCode,
                category: failure.kind.rawValue,
                since: started,
                serverCode: failure.serverCode
            )
            throw failure
        }
        recordRequest(endpoint: endpoint, url: url, status: response.statusCode, category: nil, since: started)
        return data
    }

    /// 写入诊断记录：只传方法/脱敏 URL/状态/类别/耗时，不涉及请求头与请求、响应体。
    private func recordRequest(
        endpoint: APIEndpoint,
        url: URL,
        status: Int?,
        category: String?,
        since started: UInt64,
        serverCode: Int? = nil
    ) {
        let elapsedMs = Int((DispatchTime.now().uptimeNanoseconds - started) / 1_000_000)
        requestLog?.record(
            method: endpoint.method.rawValue,
            url: url,
            statusCode: status,
            failureCategory: category,
            durationMs: elapsedMs
        )
        // 本地诊断日志只记失败（取消不记）：方法、路径模板、状态码、失败类型、业务码、耗时。
        if let category, category != NetworkFailureKind.cancelled.rawValue {
            AppLog.warn("http", Self.failureLogLine(
                method: endpoint.method.rawValue,
                path: endpoint.path,
                status: status,
                category: category,
                serverCode: serverCode,
                durationMs: elapsedMs
            ))
        }
    }

    /// 与桌面端同一格式：`fail GET /rooms/:id/messages status=500 kind=server biz=- elapsed_ms=123`。
    static func failureLogLine(method: String, path: String, status: Int?, category: String, serverCode: Int?, durationMs: Int) -> String {
        var template = LogRedactor.pathTemplate(path)
        while template.hasPrefix("/") { template.removeFirst() }
        return "fail \(method.uppercased()) /\(template) status=\(status.map(String.init) ?? "-") "
            + "kind=\(category) biz=\(serverCode.map(String.init) ?? "-") elapsed_ms=\(max(0, durationMs))"
    }

    /// 错误体的 JSON 对象（只取对象；数组、纯文本、HTML 为 nil）。
    static func errorPayload(from data: Data) -> JSONValue? {
        guard !data.isEmpty, let value = try? JSONDecoder().decode(JSONValue.self, from: data),
              case .object = value else { return nil }
        return value
    }

    /// 错误体里的业务错误码：整数或纯数字字符串；没有时为 nil。
    static func errorCode(from data: Data) -> Int? {
        guard !data.isEmpty,
              let object = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else { return nil }
        if let number = object["code"] as? NSNumber, CFGetTypeID(number) != CFBooleanGetTypeID() {
            return number.intValue
        }
        if let text = object["code"] as? String { return Int(text.trimmingCharacters(in: .whitespaces)) }
        return nil
    }

    private func errorMessage(from data: Data) -> String? {
        guard !data.isEmpty else {
            return nil
        }
        if let errorResponse = try? decoder.decode(BackendErrorResponse.self, from: data),
           let message = errorResponse.preferredMessage {
            return message
        }

        // 非 JSON 错误体（网关 HTML、纯文本）不当原文：调用方回落为 `HTTP n`，界面按状态码给分类提示（T051 审查 F2）。
        guard let object = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else {
            return nil
        }
        return object["message"] as? String
            ?? object["error"] as? String
            ?? object["detail"] as? String
    }
}
