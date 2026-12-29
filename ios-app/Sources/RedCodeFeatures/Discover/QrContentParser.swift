import Foundation

/// 二维码内容分类，对照 Android `QrCodeDecoder.parse` 的 `QrPayload`，并扩展群二维码。
public enum QrContent: Equatable, Sendable {
    /// 个人二维码（旧版固定内容）：`redcode-im://user/<uuid>`。
    case user(userID: String)
    /// 个人二维码（019 可重置令牌）：`redcode-im://u/<token>` 或 `https://www.imchatly.com/u/<token>`。
    case userToken(token: String)
    /// 群二维码：`redcode-im://group/<uuid>`（Android 暂无群码，iOS 先行约定，E 批次接入加群页）；
    /// 或 v4 群邀请链接 `https://www.imchatly.com/g/<code>`（`a.imchatly.com` 同样识别，011 FR-027），此时 `code` 为 22 位邀请码。
    case group(code: String)
    /// 电脑端扫码登录：内容中含登录会话 UUID（与 Android 一致，只取第一个 UUID）。
    case loginSession(qrID: String)
    /// 非本应用二维码或内容无效。
    case unknown
}

/// 纯逻辑解析与生成，可单测；格式与 Android 保持一致。
public enum QrContentParser {
    public static let userPrefix = "redcode-im://user/"
    public static let groupPrefix = "redcode-im://group/"
    /// 019 令牌码前缀。
    public static let userTokenPrefix = "redcode-im://u/"
    /// 令牌码的网页落地地址主机（`/u/<token>`）。
    public static let userTokenHosts: Set<String> = ["www.imchatly.com", "imchatly.com", "a.imchatly.com"]

    public static func parse(_ text: String?) -> QrContent {
        let trimmed = text?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        guard !trimmed.isEmpty else { return .unknown }

        if let token = userToken(from: trimmed) {
            return .userToken(token: token)
        }
        if trimmed.range(of: userPrefix, options: [.anchored, .caseInsensitive]) != nil {
            let rest = String(trimmed.dropFirst(userPrefix.count))
            return canonicalUUID(rest).map { .user(userID: $0) } ?? .unknown
        }
        if trimmed.range(of: groupPrefix, options: [.anchored, .caseInsensitive]) != nil {
            let rest = String(trimmed.dropFirst(groupPrefix.count))
            return canonicalUUID(rest).map { .group(code: $0) } ?? .unknown
        }
        // v4 群邀请链接（官方站点 `www.imchatly.com` / `a.imchatly.com` 的 `/g/<22 位邀请码>`，不含 UUID，不会与扫码登录混淆）。
        if let code = V4InviteLinkCode.code(fromRecognizedLink: trimmed) {
            return .group(code: code)
        }
        if let qrID = extractLoginQrID(trimmed) {
            return .loginSession(qrID: qrID)
        }
        return .unknown
    }

    /// 令牌码里的令牌（URL 安全 Base64 字符，8～64 位）；不是令牌码返回 nil。
    public static func userToken(from text: String) -> String? {
        let trimmed = text.trimmingCharacters(in: .whitespacesAndNewlines)
        var candidate: String?
        if trimmed.range(of: userTokenPrefix, options: [.anchored, .caseInsensitive]) != nil {
            candidate = String(trimmed.dropFirst(userTokenPrefix.count))
        } else if let components = URLComponents(string: trimmed),
                  let scheme = components.scheme?.lowercased(), scheme == "https" || scheme == "http",
                  let host = components.host?.lowercased(), userTokenHosts.contains(host) {
            let segments = components.path.split(separator: "/").map(String.init)
            if segments.count == 2, segments[0] == "u" { candidate = segments[1] }
        }
        guard var token = candidate else { return nil }
        if let cut = token.firstIndex(where: { $0 == "?" || $0 == "#" || $0 == "/" }) { token = String(token[..<cut]) }
        guard token.range(of: "^[A-Za-z0-9_-]{8,64}$", options: .regularExpression) != nil else { return nil }
        return token
    }

    public static func userTokenPayload(token: String) -> String {
        userTokenPrefix + token
    }

    public static func userPayload(userID: String) -> String? {
        canonicalUUID(userID).map { userPrefix + $0 }
    }

    public static func groupPayload(groupID: String) -> String? {
        canonicalUUID(groupID).map { groupPrefix + $0 }
    }

    public static func extractLoginQrID(_ text: String?) -> String? {
        guard let trimmed = text?.trimmingCharacters(in: .whitespacesAndNewlines), !trimmed.isEmpty else { return nil }
        guard let range = trimmed.range(of: uuidPattern, options: .regularExpression) else { return nil }
        return String(trimmed[range]).lowercased()
    }

    /// 严格 UUID（8-4-4-4-12）；返回小写规范形式，否则 nil。
    static func canonicalUUID(_ value: String) -> String? {
        let candidate = value.trimmingCharacters(in: .whitespacesAndNewlines)
        guard candidate.range(of: "^" + uuidPattern + "$", options: .regularExpression) != nil else { return nil }
        return candidate.lowercased()
    }

    private static let uuidPattern = "[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}"
}
