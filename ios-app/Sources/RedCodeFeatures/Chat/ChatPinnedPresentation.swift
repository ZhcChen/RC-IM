import SwiftUI
import RedCodeNetworking

/// 置顶栏 / 置顶列表的展示文案（纯函数，便于 host 单测）。
enum ChatPinnedPresentation {
    /// 1 条显示“置顶消息”，2 条以上带数量。
    static func title(count: Int) -> String {
        count >= 2
            ? RedCodeL10n.format("chat_pinned_count", count)
            : RedCodeL10n.string("chat_pinned_label")
    }

    /// 完整内容：文本不截断；媒体/文件复用会话列表的预览标签（文件附带文件名，带说明文字时拼在标签后）。
    static func fullText(_ message: ChatMessage) -> String {
        if message.isDeleted {
            return RedCodeL10n.string("chat_deleted_placeholder")
        }
        let text = V4MessageText.visibleText(message)
        if message.messageType == .system {
            return text.isEmpty ? message.previewText : RedCodeUserText.localizedSummary(text)
        }
        guard let media = mediaLabel(message) else {
            return text.isEmpty ? message.previewText : text
        }
        return text.isEmpty ? media : "\(media) \(text)"
    }

    /// 置顶栏单行预览：把换行折叠成空格，由视图做一行截断。
    static func previewLine(_ message: ChatMessage) -> String {
        fullText(message)
            .components(separatedBy: .newlines)
            .map { $0.trimmingCharacters(in: .whitespaces) }
            .filter { !$0.isEmpty }
            .joined(separator: " ")
    }

    static func timeLabel(_ date: Date, now: Date = Date()) -> String {
        ChatPresentation.listTime(date, now: now, yesterdayLabel: RedCodeL10n.string("chat_yesterday"))
    }

    private static func mediaLabel(_ message: ChatMessage) -> String? {
        let type: ChatMessageType
        if message.messageType != .text {
            type = message.messageType
        } else if let first = message.parts.first(where: { $0.partType != .text }) {
            // 包含未知分片时 first.partType 为 `.unknown`，下方按不支持占位。
            type = first.partType
        } else {
            return nil
        }
        let label: String
        switch type {
        case .image: label = RedCodeL10n.string("chat_preview_image")
        case .audio: label = RedCodeL10n.string("chat_preview_voice")
        case .video: label = RedCodeL10n.string("chat_preview_video")
        case .file: label = RedCodeL10n.string("chat_preview_file")
        case .mixed: label = RedCodeL10n.string("chat_preview_media")
        case .system: label = RedCodeL10n.string("chat_preview_system")
        case .text: return nil
        case .unknown: label = UnsupportedMessageText.bracketedPlaceholder
        }
        if type == .file || type == .mixed,
           let name = message.attachments.compactMap(\.name).first?.trimmingCharacters(in: .whitespacesAndNewlines),
           !name.isEmpty {
            return "\(label) \(name)"
        }
        return label
    }
}
