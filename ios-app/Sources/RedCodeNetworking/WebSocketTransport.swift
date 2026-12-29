import Foundation
import RedCodeCore

/// WebSocket 下行帧：`format=json` 为文本，`format=proto` / `format=proto2` 为 Protobuf 二进制。
public enum WebSocketFrame: Equatable, Sendable {
    case text(String)
    case binary(Data)
}

public protocol WebSocketTransport: Sendable {
    func connect(url: URL) async throws
    func sendText(_ text: String) async throws
    func receiveText() async throws -> String
    /// 接收一帧文本或二进制。默认实现退化为 `receiveText()`，只支持文本的替身无需改动。
    func receiveFrame() async throws -> WebSocketFrame
    func close() async
}

extension WebSocketTransport {
    public func receiveFrame() async throws -> WebSocketFrame {
        .text(try await receiveText())
    }
}

public actor URLSessionWebSocketTransport: WebSocketTransport {
    private let session: URLSession
    private let clientVersion: ClientVersionInfo
    private var task: URLSessionWebSocketTask?

    public init(session: URLSession = .shared, clientVersion: ClientVersionInfo = .current) {
        self.session = session
        self.clientVersion = clientVersion
    }

    /// 握手请求：带版本上报头 `X-Client-Platform/Version/Build`（011 FR-052，服务端请求头优先于查询参数）。
    public static func handshakeRequest(url: URL, clientVersion: ClientVersionInfo = .current) -> URLRequest {
        var request = URLRequest(url: url)
        clientVersion.apply(to: &request)
        return request
    }

    public func connect(url: URL) async throws {
        let task = session.webSocketTask(with: Self.handshakeRequest(url: url, clientVersion: clientVersion))
        self.task = task
        task.resume()
    }

    public func sendText(_ text: String) async throws {
        guard let task else {
            throw RedCodeError.network("WebSocket 尚未连接")
        }
        try await task.send(.string(text))
    }

    public func receiveText() async throws -> String {
        switch try await receiveFrame() {
        case .text(let text):
            return text
        case .binary:
            throw RedCodeError.network("收到 WebSocket binary frame，请使用 receiveFrame()")
        }
    }

    public func receiveFrame() async throws -> WebSocketFrame {
        guard let task else {
            throw RedCodeError.network("WebSocket 尚未连接")
        }
        let message: URLSessionWebSocketTask.Message
        do {
            message = try await task.receive()
        } catch {
            // 诊断日志：对端关闭码与握手 HTTP 状态（取不到时为 -）。
            let status = (task.response as? HTTPURLResponse)?.statusCode
            AppLog.info(
                "realtime",
                "transport receive ended close_code=\(task.closeCode.rawValue) http=\(status.map(String.init) ?? "-")"
            )
            // 握手被服务端以 426（客户端版本过低）拒绝时抛出明确的升级错误。
            if let failure = Self.upgradeRequiredFailure(response: task.response) {
                ClientUpgradeSignal.shared.raise()
                throw failure
            }
            if let closed = Self.closedError(closeCode: task.closeCode.rawValue, httpStatus: status, underlying: error) {
                throw closed
            }
            throw error
        }
        switch message {
        case .string(let text):
            return .text(text)
        case .data(let data):
            return .binary(data)
        @unknown default:
            throw RedCodeError.network("未知 WebSocket frame")
        }
    }

    /// 握手响应为 HTTP 426 时返回 `NetworkFailureKind.upgradeRequired`，否则 nil。
    public static func upgradeRequiredFailure(response: URLResponse?) -> NetworkFailure? {
        guard let http = response as? HTTPURLResponse,
              http.statusCode == NetworkFailure.upgradeRequiredStatusCode else { return nil }
        return NetworkFailure.http(statusCode: http.statusCode, message: "HTTP \(http.statusCode)")
    }

    /// 收到对端关闭帧（关闭码非 0）或握手 HTTP 状态不是 101 时，带上关闭码/状态码供重连分类；否则返回 nil 保留原始错误。
    public static func closedError(closeCode: Int, httpStatus: Int?, underlying: Error) -> WebSocketClosedError? {
        let code = closeCode == URLSessionWebSocketTask.CloseCode.invalid.rawValue ? nil : closeCode
        let status = httpStatus == 101 ? nil : httpStatus
        guard code != nil || status != nil else { return nil }
        let message = (underlying as? LocalizedError)?.errorDescription ?? underlying.localizedDescription
        return WebSocketClosedError(closeCode: code, httpStatus: status, message: message)
    }

    public func close() async {
        task?.cancel(with: .normalClosure, reason: nil)
        task = nil
    }
}
