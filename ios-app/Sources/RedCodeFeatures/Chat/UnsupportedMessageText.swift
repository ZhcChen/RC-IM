import Foundation
import RedCodeNetworking

/// 当前版本不认识的内容统一占位（FR-050），规则与 Android/桌面一致：
/// 类型未知但有正文 → 显示正文；没有可显示的文字 → 显示「当前版本不支持此消息」，不出现空白气泡。
public enum UnsupportedMessageText {
    public static var placeholder: String { RedCodeL10n.string("chat_unsupported_message") }

    /// 摘要场景（会话列表、通知、置顶栏）使用的带方括号写法，与 `[Imagen]` 等摘要一致。
    public static var bracketedPlaceholder: String { "[\(placeholder)]" }
}

public extension ChatMessage {
    /// 含不支持内容且没有可显示的正文/附件时返回占位文字；否则返回 nil，由调用方走原有展示逻辑。
    ///
    /// 消息类型未知时，即使带有可识别的附件也补占位（附件照常显示），提示用户内容不完整。
    var unsupportedPlaceholderIfNeeded: String? {
        guard hasUnsupportedContent,
              content.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else {
            return nil
        }
        if !messageType.isKnown || attachments.isEmpty {
            return UnsupportedMessageText.placeholder
        }
        return nil
    }
}

public extension ChatMessageQuote {
    /// 被引用的是贴纸：任一 image 部件带 `extra.sticker`。
    var isSticker: Bool {
        parts.contains { $0.partType == .image && $0.extra?.sticker != nil }
    }

    /// 带说明文字的附件消息：摘要 content 含占位（`正文 [图片]`）时只取文字。
    /// 优先取 text 部件；parts 为空（老数据）时从 content 去掉占位后看是否剩非空文字。无文字返回 nil。
    private var captionText: String? {
        guard content.contains("[") else { return nil }
        let stripped = RedCodeUserText.removingPlaceholderTokens(content)
        guard stripped != content else { return nil }
        let partText = parts
            .filter { $0.partType == .text }
            .compactMap { $0.text?.trimmingCharacters(in: .whitespacesAndNewlines) }
            .filter { !$0.isEmpty }
            .joined(separator: " ")
        if !partText.isEmpty { return partText }
        return stripped.isEmpty ? nil : stripped
    }

    /// 引用预览文字：贴纸（部件 `extra.sticker`）显示“贴纸”；有正文显示正文；不支持的类型显示占位；其余缺省为「[消息]」。
    var previewText: String {
        // 019 T044：被引用消息已撤回 / 删除时只显示占位（服务端不再带原文）。
        if isDeleted { return RedCodeL10n.string("chat_message_deleted") }
        // 011 T032：贴纸正文与普通图片同为 `[图片]`，按部件识别；早期正文 `[Sticker]` 走下面的本地化。
        if isSticker { return RedCodeUserText.localizedSummary(RedCodeUserText.stickerPlaceholder) }
        if let caption = captionText { return caption }
        if !content.isEmpty { return RedCodeUserText.localizedSummary(content) }
        if !messageType.isKnown || parts.contains(where: { !$0.isSupported }) {
            return UnsupportedMessageText.placeholder
        }
        return "[\(RedCodeL10n.string("chat_type_message"))]"
    }
}
