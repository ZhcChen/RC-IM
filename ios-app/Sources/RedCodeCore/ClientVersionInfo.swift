import Foundation

/// 共享包运行平台（018 FR-003）：同一套 Swift 包同时编进 iOS App 与 macOS App，
/// 上报给服务端的平台串、默认设备名按编译目标取值；iOS 取值与改造前完全一致。
public enum ClientPlatform: String, CaseIterable, Equatable, Sendable {
    case iOS = "ios"
    case macOS = "macos"

    /// 当前编译目标（iOS 设备与模拟器为 `.iOS`，其余 Apple 宿主为 `.macOS`）。
    public static var current: ClientPlatform {
        #if os(iOS)
        return .iOS
        #else
        return .macOS
        #endif
    }

    /// 服务端 `Platform` 枚举值（`api/src/database/models.rs`）：版本头、版本检查、登录/扫码、推送注册使用。
    public var identifier: String { rawValue }

    /// 登录/注册默认设备名：iOS 16 起系统不再暴露用户自定义设备名，iOS 固定 “iOS”，Mac 固定 “Mac”。
    public var defaultDeviceName: String {
        switch self {
        case .iOS: "iOS"
        case .macOS: "Mac"
        }
    }

    /// 诊断日志导出 `summary.txt` 首行（iOS 保持原文 “Chatly iOS diagnostic logs”）。
    public var diagnosticLogTitle: String {
        switch self {
        case .iOS: "Chatly iOS diagnostic logs"
        case .macOS: "Chatly macOS diagnostic logs"
        }
    }

    /// E2EE 设备注册的 `client_platform`：服务端只接受 android / ios / h5 / desktop
    /// （`api/src/handlers/e2ee.rs`），Mac 归入 `desktop`，与 E2EE 运行时门禁的最低版本键一致。
    public var e2eeClientPlatform: String {
        switch self {
        case .iOS: "ios"
        case .macOS: "desktop"
        }
    }
}

/// 客户端版本上报（011 FR-052）：所有 API 请求与 WebSocket 握手都带
/// `X-Client-Platform` / `X-Client-Version` / `X-Client-Build`，服务端据此记录日志并判断最低支持构建号。
public struct ClientVersionInfo: Equatable, Sendable {
    public static let platformHeaderName = "X-Client-Platform"
    public static let versionHeaderName = "X-Client-Version"
    public static let buildHeaderName = "X-Client-Build"
    public static let iosPlatform = ClientPlatform.iOS.identifier
    /// 当前编译目标的平台串（iOS 为 `ios`，macOS 为 `macos`）。
    public static let currentPlatform = ClientPlatform.current.identifier

    public let platform: String
    public let version: String
    public let build: String

    public init(platform: String = ClientVersionInfo.currentPlatform, version: String, build: String) {
        self.platform = platform
        self.version = version
        self.build = build
    }

    /// 从 Info.plist 读取 `CFBundleShortVersionString` 与 `CFBundleVersion`；缺失或为空时对应头不发送。
    public init(infoDictionary: [String: Any]?) {
        self.init(
            version: Self.trimmed(infoDictionary?["CFBundleShortVersionString"]),
            build: Self.trimmed(infoDictionary?["CFBundleVersion"])
        )
    }

    /// 当前 App 的版本信息（`Bundle.main`）。
    public static let current = ClientVersionInfo(infoDictionary: Bundle.main.infoDictionary)

    /// 需要写入请求的头；值为空的项跳过（服务端把缺失视为旧版客户端，不会拦截）。
    public var headers: [(name: String, value: String)] {
        [
            (name: Self.platformHeaderName, value: platform),
            (name: Self.versionHeaderName, value: version),
            (name: Self.buildHeaderName, value: build),
        ].filter { !$0.value.isEmpty }
    }

    /// 把版本头写入请求（覆盖同名头）。
    public func apply(to request: inout URLRequest) {
        for header in headers {
            request.setValue(header.value, forHTTPHeaderField: header.name)
        }
    }

    private static func trimmed(_ value: Any?) -> String {
        (value as? String)?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
    }
}
