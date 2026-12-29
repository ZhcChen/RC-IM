import Foundation
import RedCodeCore

public struct WebSocketConfiguration: Equatable, Sendable {
    /// 下行推送格式：
    /// - `proto2`：Protobuf 二进制帧，新消息推送用紧凑的 `message_v2`（默认，带宽最省）；
    /// - `proto`：Protobuf 二进制帧，新消息推送用 v1 `message`；
    /// - `json`：文本 JSON（Protobuf 连续解码失败时的降级）。
    /// 尚未支持 `proto2` 的旧服务端会把它当作未知格式按 `json` 下发文本帧，客户端照常走文本路径。
    public static let protobuf2Format = "proto2"
    public static let protobufFormat = "proto"
    public static let jsonFormat = "json"

    public let url: URL
    public let accessToken: String?
    public let reconnectsAutomatically: Bool
    public let format: String

    public init(
        environment: RedCodeEnvironment,
        accessToken: String? = nil,
        reconnectsAutomatically: Bool = true,
        format: String = WebSocketConfiguration.protobuf2Format
    ) {
        self.url = environment.webSocketURL
        self.accessToken = accessToken
        self.reconnectsAutomatically = reconnectsAutomatically
        self.format = format
    }

    /// 按配置的 `format` 拼接握手 URL（默认 `format=proto2`）。
    public var handshakeURL: URL {
        handshakeURL(format: format)
    }

    /// 固定 `format=json` 的握手 URL（降级用）。
    public var jsonHandshakeURL: URL {
        handshakeURL(format: Self.jsonFormat)
    }

    /// 固定 `format=proto` 的握手 URL。
    public var protobufHandshakeURL: URL {
        handshakeURL(format: Self.protobufFormat)
    }

    /// 固定 `format=proto2` 的握手 URL。
    public var protobuf2HandshakeURL: URL {
        handshakeURL(format: Self.protobuf2Format)
    }

    public func handshakeURL(format: String) -> URL {
        guard var components = URLComponents(url: url, resolvingAgainstBaseURL: false) else {
            return url
        }
        var queryItems = components.queryItems ?? []
        queryItems.removeAll { $0.name == "format" }
        queryItems.append(URLQueryItem(name: "format", value: format))
        components.queryItems = queryItems
        return components.url ?? url
    }
}
