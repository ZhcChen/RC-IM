import Foundation
import RedCodeCore

// 011 T048：从外部打开应用的链接（URL scheme `redcode-im://` 与通用链接 `https://www.imchatly.com/g/<code>`）。
// 目前只路由群邀请：`redcode-im://group/<群 ID>`（群二维码内容）与 `/g/<22 位邀请码>`（邀请链接，`www` / `a` 两个主机）
// → 聊天 Tab 的加群确认页。个人二维码令牌 `redcode-im://u/<token>` 等其它链接只记日志、不处理。

/// 外部链接要去的页面。
public enum ExternalLinkTarget: Equatable, Sendable {
    /// 加群确认页；`code` 为群 ID（群二维码）或 22 位邀请码（邀请链接），与扫码加群同一入口。
    case joinGroup(code: String)
}

/// 外部链接解析（纯逻辑，可单测）。
public enum ExternalLinkParser {
    public static let scheme = "redcode-im"

    public static func target(for url: URL) -> ExternalLinkTarget? {
        guard let scheme = url.scheme?.lowercased(), scheme == Self.scheme || scheme == "https" || scheme == "http" else {
            return nil
        }
        switch QrContentParser.parse(url.absoluteString) {
        case .group(let code):
            return .joinGroup(code: code)
        case .user, .userToken, .loginSession, .unknown:
            return nil
        }
    }
}

/// 一次外部打开请求；同一链接重复打开也会再次路由（`id` 不同）。
public struct ExternalLinkRequest: Identifiable, Equatable, Sendable {
    public let id: UUID
    public let target: ExternalLinkTarget

    public init(id: UUID = UUID(), target: ExternalLinkTarget) {
        self.id = id
        self.target = target
    }
}

/// 保存待处理的外部链接：未登录时先留着，进入主界面后由外壳消费并打开对应页面。
@MainActor
public final class ExternalLinkController: ObservableObject {
    @Published public private(set) var pending: ExternalLinkRequest?

    public init() {}

    /// 收到 `onOpenURL` / 通用链接；能识别时记为待处理并返回 true。
    @discardableResult
    public func receive(_ url: URL) -> Bool {
        guard let target = ExternalLinkParser.target(for: url) else {
            AppLog.info("deeplink", "ignored scheme=\(url.scheme ?? "-") host=\(url.host ?? "-")")
            return false
        }
        AppLog.info("deeplink", "received \(Self.logName(target))")
        pending = ExternalLinkRequest(target: target)
        return true
    }

    /// 取出待处理的链接（取出后清空）。
    public func consume() -> ExternalLinkTarget? {
        defer { pending = nil }
        return pending?.target
    }

    private static func logName(_ target: ExternalLinkTarget) -> String {
        switch target {
        case .joinGroup(let code): "join-group code=\(code.prefix(4))…"
        }
    }
}
