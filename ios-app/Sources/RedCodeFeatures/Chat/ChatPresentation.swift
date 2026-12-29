import Foundation
import RedCodeNetworking

// 批次 B：会话列表 / 聊天详情的纯展示逻辑（可单测，无 SwiftUI 依赖）。

/// 会话列表分区（对照 Android `chatListSections`）：收藏夹 + 置顶合并为顶部卡片，其余为最近会话。
public struct ChatListSections: Equatable {
    public let favorite: [ChatSummary]
    public let pinned: [ChatSummary]
    public let recent: [ChatSummary]

    public init(chats: [ChatSummary]) {
        favorite = chats.filter { $0.roomType == .favorite }
        pinned = chats.filter { $0.isPinned && $0.roomType != .favorite }
        recent = chats.filter { !$0.isPinned && $0.roomType != .favorite }
    }

    public var topCard: [ChatSummary] { favorite + pinned }
}

/// 群头像 2x2 九宫格的一格（对照 Android `groupAvatarTiles`）。
public struct GroupAvatarTile: Equatable, Identifiable {
    public let member: RoomMember?
    public let moreCount: Int

    public var id: String { member?.userID ?? "more-\(moreCount)" }

    /// 当前用户移到末尾，最多展示 4 人；不足 4 格且有剩余成员时补一个 “+N”。
    public static func tiles(members: [RoomMember], currentUserID: String, memberCount: Int? = nil) -> [GroupAvatarTile] {
        let ordered: [RoomMember]
        if currentUserID.isEmpty {
            ordered = members
        } else {
            ordered = members.filter { $0.userID != currentUserID } + members.filter { $0.userID == currentUserID }
        }
        let shown = ordered.prefix(4).map { GroupAvatarTile(member: $0, moreCount: 0) }
        let total = memberCount ?? members.count
        let remaining = max(total - shown.count, 0)
        if remaining > 0 && shown.count < 4 {
            return shown + [GroupAvatarTile(member: nil, moreCount: remaining)]
        }
        return Array(shown)
    }
}

public enum ChatPresentation {
    /// 会话列表时间：当天 HH:mm，昨天用文案，其余 MM-dd HH:mm（对照 Android `formatChatTime`）。
    public static func listTime(
        _ date: Date?,
        now: Date = Date(),
        calendar: Calendar = .current,
        yesterdayLabel: String
    ) -> String {
        guard let date, date.timeIntervalSince1970 > 0 else { return "" }
        let formatter = DateFormatter()
        formatter.calendar = calendar
        formatter.timeZone = calendar.timeZone
        if calendar.isDate(date, inSameDayAs: now) {
            formatter.dateFormat = "HH:mm"
            return formatter.string(from: date)
        }
        if let yesterday = calendar.date(byAdding: .day, value: -1, to: now), calendar.isDate(date, inSameDayAs: yesterday) {
            return yesterdayLabel
        }
        formatter.dateFormat = "MM-dd HH:mm"
        return formatter.string(from: date)
    }

    /// 消息气泡内时间 HH:mm。
    public static func messageTime(_ date: Date, calendar: Calendar = .current) -> String {
        let formatter = DateFormatter()
        formatter.calendar = calendar
        formatter.timeZone = calendar.timeZone
        formatter.dateFormat = "HH:mm"
        return formatter.string(from: date)
    }

    /// 日期分隔标签（对照 Android `messageDayLabel`）：今天/昨天/前天，其余按语言区域 “MMM d”。
    public static func dayLabel(
        for day: Date,
        today: Date,
        calendar: Calendar = .current,
        locale: Locale,
        todayLabel: String,
        yesterdayLabel: String,
        dayBeforeYesterdayLabel: String
    ) -> String {
        if calendar.isDate(day, inSameDayAs: today) { return todayLabel }
        if let d1 = calendar.date(byAdding: .day, value: -1, to: today), calendar.isDate(day, inSameDayAs: d1) {
            return yesterdayLabel
        }
        if let d2 = calendar.date(byAdding: .day, value: -2, to: today), calendar.isDate(day, inSameDayAs: d2) {
            return dayBeforeYesterdayLabel
        }
        let formatter = DateFormatter()
        formatter.calendar = calendar
        formatter.timeZone = calendar.timeZone
        formatter.locale = locale
        formatter.setLocalizedDateFormatFromTemplate("MMMd")
        return formatter.string(from: day)
    }

    /// 带日期分隔的消息时间线条目。
    public enum TimelineEntry: Equatable, Identifiable {
        case day(key: String, label: String)
        case message(ChatMessage)

        public var id: String {
            switch self {
            case .day(let key, _): return "day-\(key)"
            case .message(let message): return message.id
            }
        }
    }

    /// 按自然日在消息之间插入日期标签；输入需已按时间升序。
    public static func timeline(
        messages: [ChatMessage],
        calendar: Calendar = .current,
        label: (Date) -> String
    ) -> [TimelineEntry] {
        var entries: [TimelineEntry] = []
        var lastDay: DateComponents?
        for message in messages {
            let components = calendar.dateComponents([.year, .month, .day], from: message.timestamp)
            if components != lastDay {
                let key = "\(components.year ?? 0)-\(components.month ?? 0)-\(components.day ?? 0)"
                entries.append(.day(key: key, label: label(message.timestamp)))
                lastDay = components
            }
            entries.append(.message(message))
        }
        return entries
    }

    /// 头像底色（对照 Android `avatarTonePalette`）；种子哈希用稳定算法，避免 Swift 随机化哈希。
    public static let avatarTonePalette: [UInt32] = [
        0xFF7A_73FF, 0xFFE8_823F, 0xFF25_63EB, 0xFFC4_3F8D,
        0xFF14_B8A6, 0xFF0F_9D58, 0xFF8B_5CF6, 0xFF64_748B,
    ]

    public static func avatarToneIndex(seed: String) -> Int {
        // 与 Java String.hashCode 同一算法，保证双端同一用户底色一致。
        var hash: Int32 = 0
        for unit in seed.utf16 {
            hash = hash &* 31 &+ Int32(unit)
        }
        return Int(hash & Int32.max) % avatarTonePalette.count
    }

    /// 收藏消息类型文案 key 与图标。
    public static func favoriteTypeLabelKey(_ type: String) -> String {
        switch type {
        case "text": return "chat_type_text"
        case "file": return "chat_type_file"
        case "link": return "chat_type_link"
        case "image": return "chat_type_image"
        case "audio": return "chat_type_audio"
        case "video": return "chat_type_video"
        case "contact_card", "contact": return "chat_type_contact"
        default: return "chat_type_message"
        }
    }

    public static func favoriteTypeSymbol(_ type: String) -> String {
        switch type {
        case "file": return "doc.text"
        case "link": return "link"
        case "image": return "photo"
        case "audio": return "mic"
        case "video": return "video"
        case "contact_card", "contact": return "person"
        default: return "bookmark"
        }
    }

    /// 高亮分段（对照 Android `buildHighlightedText`）：不区分大小写，命中片段原样保留。
    public struct HighlightSegment: Equatable {
        public let text: String
        public let isMatch: Bool
    }

    public static func highlightSegments(text: String, query: String) -> [HighlightSegment] {
        let keyword = query.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !keyword.isEmpty, !text.isEmpty else { return [HighlightSegment(text: text, isMatch: false)] }
        var segments: [HighlightSegment] = []
        var cursor = text.startIndex
        while cursor < text.endIndex,
              let found = text.range(of: keyword, options: .caseInsensitive, range: cursor..<text.endIndex) {
            if found.lowerBound > cursor {
                segments.append(HighlightSegment(text: String(text[cursor..<found.lowerBound]), isMatch: false))
            }
            segments.append(HighlightSegment(text: String(text[found]), isMatch: true))
            cursor = found.upperBound
        }
        if cursor < text.endIndex {
            segments.append(HighlightSegment(text: String(text[cursor...]), isMatch: false))
        }
        return segments
    }
}
