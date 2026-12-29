import Foundation
import RedCodeCore
import RedCodeNetworking

/// 服务端群公告系统消息（`message_type=system`）。
///
/// 正文是西语固定句式 `{显示名} actualizó el anuncio del grupo` / `{显示名} eliminó el anuncio del grupo`，
/// 文本分片 `extra` = `{"system_event":"group_announcement","action":"updated"|"deleted","actor_id":"<uuid>"}`。
/// 识别优先看 extra；没有 extra（旧缓存、会话列表预览只有正文）时回退正则匹配两种句式。
public struct GroupAnnouncementSystemNotice: Equatable, Sendable {
    public enum Action: String, Equatable, Sendable {
        case updated
        case deleted
    }

    public static let systemEvent = "group_announcement"

    /// 已知动作；extra 标了群公告但动作未知时为 nil（按原文显示）。
    public let action: Action?
    /// 从正文解析出的显示名；正文不是固定句式时为 nil（按原文显示）。
    public let actorName: String?
    public let actorID: String?
    public let rawText: String

    /// 只有“更新”才提供“查看”入口（删除后没有公告可看）。
    public var offersViewAction: Bool { action == .updated }

    /// 当前界面语言的显示文案；动作未知或正文不是固定句式时原样返回正文。
    public func localizedText(language: AppLanguage? = nil) -> String {
        guard let action, let actorName else { return rawText }
        let key = action == .updated
            ? "chat_system_group_announcement_updated"
            : "chat_system_group_announcement_deleted"
        return String(format: RedCodeL10n.string(key, language: language), actorName)
    }

    // MARK: - 识别

    private static let patterns: [(Action, NSRegularExpression?)] = [
        (.updated, try? NSRegularExpression(pattern: "^(.+) actualizó el anuncio del grupo$", options: [.dotMatchesLineSeparators])),
        (.deleted, try? NSRegularExpression(pattern: "^(.+) eliminó el anuncio del grupo$", options: [.dotMatchesLineSeparators])),
    ]

    /// 按正文句式匹配：返回 (动作, 显示名)。
    static func matchText(_ text: String) -> (Action, String)? {
        guard text.hasSuffix(" anuncio del grupo") else { return nil }
        let range = NSRange(text.startIndex..., in: text)
        for (action, regex) in patterns {
            guard let match = regex?.firstMatch(in: text, range: range),
                  let nameRange = Range(match.range(at: 1), in: text) else { continue }
            let name = text[nameRange].trimmingCharacters(in: .whitespacesAndNewlines)
            if !name.isEmpty { return (action, name) }
        }
        return nil
    }

    /// 识别一条消息：系统消息才识别（extra 优先，缺失回退正文句式）。
    public static func parse(_ message: ChatMessage) -> GroupAnnouncementSystemNotice? {
        guard message.messageType == .system, !message.isDeleted else { return nil }
        let extra = message.parts.compactMap(\.extra).first { $0.systemEvent != nil }
        return parse(text: message.content, extra: extra)
    }

    /// 识别正文 + 可选 extra。extra 标了其它系统事件时不识别。
    public static func parse(text: String, extra: ChatMessagePart.Extra?) -> GroupAnnouncementSystemNotice? {
        let trimmed = text.trimmingCharacters(in: .whitespacesAndNewlines)
        let matched = matchText(trimmed)
        if let extra, let event = extra.systemEvent {
            guard event == systemEvent else { return nil }
            let action = extra.action.flatMap(Action.init(rawValue:))
            // 正文句式与 extra 动作不一致时，以 extra 为准但不套模板（显示名不可靠），按原文显示。
            let name = matched.flatMap { $0.0 == action ? $0.1 : nil }
            return GroupAnnouncementSystemNotice(action: action, actorName: name, actorID: extra.actorID, rawText: trimmed)
        }
        guard let (action, name) = matched else { return nil }
        return GroupAnnouncementSystemNotice(action: action, actorName: name, actorID: nil, rawText: trimmed)
    }
}

extension RedCodeUserText {
    /// 会话列表 / 搜索等只有正文的摘要：命中群公告句式时本地化，否则返回 nil。
    public static func localizedGroupAnnouncementNotice(_ text: String, language: AppLanguage? = nil) -> String? {
        GroupAnnouncementSystemNotice.parse(text: text, extra: nil)?.localizedText(language: language)
    }
}
